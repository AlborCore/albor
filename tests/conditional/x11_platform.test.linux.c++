#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>

#include <gtest/gtest.h>
#include <xcb/xcb.h>

#include "albor/core/clipboard.h"
#include "albor/core/env.h"
#include "albor/core/geometry.h"
#include "albor/platform/linux/common/input_normalization.h"
#include "albor/platform/linux/x11/clipboard_dispatch.linux.h"
#include "albor/platform/linux/x11/connection.linux.h"
#include "albor/platform/linux/x11/event_dispatch.linux.h"
#include "albor/platform/linux/x11/native_surface.linux.h"
#include "albor/platform/linux/x11/platform_window.linux.h"
#include "albor/render/icon_set.h"
#include "albor/render/resource_factory.h"
#include "albor/ui/ui_event.h"
#include "albor/window/platform_window.h"
#include "albor/window/window_metrics.h"
#include "albor/window/window_options.h"

using namespace albor;

namespace
{
    // the listener a test window reports its events through, which the framework never owns (§5.3)
    class X11TestListener final : public PlatformWindowListener
    {
    public:
        // every close request the window manager raised, which a granted request follows (§5.2)
        std::size_t close_requests = 0;

        // every resize the platform reported, which a configure raises (§5.3)
        std::size_t resizes = 0;

        // every close the platform reported, which a granted request and a dismissal raise (§5.2)
        std::size_t closed = 0;

        // the events the platform normalized, which the key and pointer tests read (§8.3)
        std::vector<Event> events;

        // override: count the resize, which a configure raises (§5.3)
        void on_platform_resize(const WindowMetrics&) override { resizes++; }

        // override: grant every close a window manager asks for, which the test window expects (§5.2)
        bool on_platform_close_request() override {
            close_requests++;
            return true;
        }

        // override: count the close, which the framework tears the window down for (§5.2)
        void on_platform_closed() override { closed++; }

        // override: the frame pacing is driven by the loop, which this suite does not run (§4.3)
        void on_platform_frame() override {}

        // override: keep the normalized event, which the input tests read (§8.3)
        void on_platform_event(const Event& event) override { events.push_back(event); }

        // override: the focus loss needs no handling in these tests (§8.3)
        void on_platform_focus_lost() override {}

        // override: the pointer exit needs no handling in these tests (§8.3)
        void on_platform_pointer_exited() override {}

        // override: the appearance change needs no handling in these tests (§8.4)
        void on_platform_appearance_changed(const SystemAppearance&) override {}
    };

    // the atoms one test clipboard client interns, which the owner and requestor both name (§3.5)
    struct TestClipboardAtoms
    {
        // the clipboard selection itself
        xcb_atom_t clipboard = XCB_NONE;

        // the target list a requestor asks for first
        xcb_atom_t targets = XCB_NONE;

        // the utf8 text target
        xcb_atom_t utf8 = XCB_NONE;

        // the latin1 text target
        xcb_atom_t string = XCB_NONE;

        // the legacy text target
        xcb_atom_t text = XCB_NONE;

        // the incremental transfer target
        xcb_atom_t incr = XCB_NONE;

        // the property the test requestor reads
        xcb_atom_t property = XCB_NONE;
    };

    // one xcb client the clipboard tests drive, which owns a hidden window on its own connection (§3.5)
    class TestClipboardClient
    {
    public:
        TestClipboardClient() {
            m_connection = xcb_connect(nullptr, &m_screen_index);
            if (m_connection == nullptr || xcb_connection_has_error(m_connection) != 0) {
                if (m_connection != nullptr)
                    xcb_disconnect(m_connection);
                m_connection = nullptr;
                return;
            }
            xcb_screen_iterator_t iterator = xcb_setup_roots_iterator(xcb_get_setup(m_connection));
            for (int index = 0; index < m_screen_index && iterator.rem != 0; index++)
                xcb_screen_next(&iterator);
            m_screen = iterator.data;
            if (m_screen == nullptr) {
                xcb_disconnect(m_connection);
                m_connection = nullptr;
                return;
            }
            m_window = xcb_generate_id(m_connection);
            const std::uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
            xcb_create_window(m_connection, XCB_COPY_FROM_PARENT, m_window, m_screen->root, 0, 0, 1, 1, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, XCB_COPY_FROM_PARENT, XCB_CW_EVENT_MASK, &mask);
            m_atoms.clipboard = intern("CLIPBOARD");
            m_atoms.targets = intern("TARGETS");
            m_atoms.utf8 = intern("UTF8_STRING");
            m_atoms.string = intern("STRING");
            m_atoms.text = intern("TEXT");
            m_atoms.incr = intern("INCR");
            m_atoms.property = intern("ALBOR_TEST_CLIPBOARD");
            xcb_flush(m_connection);
        }

        virtual ~TestClipboardClient() {
            if (m_connection == nullptr)
                return;
            if (m_window != XCB_NONE)
                xcb_destroy_window(m_connection, m_window);
            xcb_disconnect(m_connection);
        }

        TestClipboardClient(const TestClipboardClient&) = delete;
        TestClipboardClient& operator=(const TestClipboardClient&) = delete;
        TestClipboardClient(TestClipboardClient&&) = delete;
        TestClipboardClient& operator=(TestClipboardClient&&) = delete;

        [[nodiscard]] bool ready() const { return m_connection != nullptr && m_window != XCB_NONE; }

        [[nodiscard]] xcb_connection_t* connection() const { return m_connection; }

        [[nodiscard]] xcb_window_t window() const { return m_window; }

        [[nodiscard]] const TestClipboardAtoms& atoms() const { return m_atoms; }

    protected:
        [[nodiscard]] xcb_atom_t intern(const char* name) const {
            const xcb_intern_atom_cookie_t cookie = xcb_intern_atom(m_connection, 0, static_cast<std::uint16_t>(std::strlen(name)), name);
            xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(m_connection, cookie, nullptr);
            if (reply == nullptr)
                return XCB_NONE;
            const xcb_atom_t atom = reply->atom;
            std::free(reply);
            return atom;
        }

        xcb_connection_t* m_connection = nullptr;

        xcb_screen_t* m_screen = nullptr;

        xcb_window_t m_window = XCB_NONE;

        TestClipboardAtoms m_atoms;

        int m_screen_index = 0;
    };

    // a second connection that owns CLIPBOARD and serves the requests a paste sends (§3.5)
    class TestSelectionOwner final : public TestClipboardClient
    {
    public:
        TestSelectionOwner(std::string text, std::vector<std::string> target_names, bool refuse = false, xcb_window_t motion_target = XCB_NONE) :
            m_text(std::move(text)), m_refuse(refuse), m_motion_target(motion_target) {
            if (!ready())
                return;
            for (const std::string& name : target_names)
                m_targets.push_back(intern(name.c_str()));
            xcb_set_selection_owner(m_connection, m_window, m_atoms.clipboard, XCB_CURRENT_TIME);
            m_owns = true;
            xcb_flush(m_connection);
            m_running = true;
            m_thread = std::thread([this] { run(); });
        }

        ~TestSelectionOwner() override {
            m_running = false;
            if (m_thread.joinable())
                m_thread.join();
        }

    private:
        // one incremental reply the test owner serves, which the requestor advances (§3.5)
        struct IncrReply
        {
            // the window whose property advances the transfer
            xcb_window_t requestor = XCB_NONE;

            // the property the requestor reads and deletes
            xcb_atom_t property = XCB_NONE;

            // the target the chunks carry
            xcb_atom_t target = XCB_NONE;

            // the bytes left to write
            std::string data;

            // how many bytes were written
            std::size_t offset = 0;
        };

        void run() {
            while (m_running.load()) {
                while (xcb_generic_event_t* event = xcb_poll_for_event(m_connection)) {
                    handle(event);
                    std::free(event);
                }
                xcb_flush(m_connection);
                pollfd display = {xcb_get_file_descriptor(m_connection), POLLIN, 0};
                (void)poll(&display, 1, 10);
            }
        }

        void handle(xcb_generic_event_t* event) {
            const std::uint8_t type = event->response_type & 0x7Fu;
            if (type == XCB_SELECTION_REQUEST) {
                const auto* request = reinterpret_cast<xcb_selection_request_event_t*>(event);
                if (request->owner == m_window)
                    serve(*request);
                return;
            }
            if (type == XCB_SELECTION_CLEAR) {
                const auto* clear = reinterpret_cast<xcb_selection_clear_event_t*>(event);
                if (clear->owner == m_window && clear->selection == m_atoms.clipboard) {
                    m_owns = false;
                    m_replies.clear();
                }
                return;
            }
            if (type == XCB_PROPERTY_NOTIFY) {
                const auto* notify = reinterpret_cast<xcb_property_notify_event_t*>(event);
                for (std::size_t index = 0; index < m_replies.size(); index++) {
                    if (m_replies[index].requestor != notify->window || m_replies[index].property != notify->atom)
                        continue;
                    if (notify->state == XCB_PROPERTY_DELETE)
                        write_chunk(index);
                    return;
                }
            }
        }

        void serve(const xcb_selection_request_event_t& request) {
            if (request.selection != m_atoms.clipboard || request.requestor == XCB_NONE)
                return;
            const xcb_atom_t property = request.property != XCB_NONE ? request.property : request.target;
            if (request.target == m_atoms.targets) {
                std::vector<std::uint32_t> atoms;
                atoms.push_back(m_atoms.targets);
                for (const xcb_atom_t target : m_targets)
                    atoms.push_back(target);
                xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, request.requestor, property, XCB_ATOM_ATOM, 32, static_cast<std::uint32_t>(atoms.size()), atoms.data());
                notify(request, property);
                return;
            }
            const bool supported = std::find(m_targets.begin(), m_targets.end(), request.target) != m_targets.end();
            if (!supported || m_refuse) {
                notify(request, XCB_NONE);
                return;
            }
            if (m_motion_target != XCB_NONE && request.target == m_atoms.utf8 && !m_motion_sent) {
                xcb_motion_notify_event_t motion{};
                motion.response_type = XCB_MOTION_NOTIFY;
                motion.event = m_motion_target;
                motion.root = m_screen->root;
                motion.event_x = 4;
                motion.event_y = 4;
                motion.root_x = 4;
                motion.root_y = 4;
                motion.same_screen = 1;
                xcb_send_event(m_connection, 0, m_motion_target, 0, reinterpret_cast<const char*>(&motion));
                xcb_flush(m_connection);
                m_motion_sent = true;
            }
            if (m_text.size() > 64 * 1024) {
                start_incr(request, property);
                return;
            }
            xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, request.requestor, property, request.target, 8, static_cast<std::uint32_t>(m_text.size()), m_text.data());
            notify(request, property);
        }

        void notify(const xcb_selection_request_event_t& request, xcb_atom_t property) {
            xcb_selection_notify_event_t event{};
            event.response_type = XCB_SELECTION_NOTIFY;
            event.time = request.time;
            event.requestor = request.requestor;
            event.selection = request.selection;
            event.target = request.target;
            event.property = property;
            xcb_send_event(m_connection, 0, request.requestor, 0, reinterpret_cast<const char*>(&event));
            xcb_flush(m_connection);
        }

        void start_incr(const xcb_selection_request_event_t& request, xcb_atom_t property) {
            IncrReply reply;
            reply.requestor = request.requestor;
            reply.property = property;
            reply.target = request.target;
            reply.data = m_text;
            m_replies.push_back(std::move(reply));
            const std::uint32_t total = static_cast<std::uint32_t>(m_replies.back().data.size());
            xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, request.requestor, property, m_atoms.incr, 32, 1, &total);
            const std::uint32_t mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
            xcb_change_window_attributes(m_connection, request.requestor, XCB_CW_EVENT_MASK, &mask);
            notify(request, property);
        }

        void write_chunk(std::size_t index) {
            IncrReply& reply = m_replies[index];
            if (reply.offset >= reply.data.size()) {
                xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, reply.requestor, reply.property, reply.target, 8, 0, nullptr);
                xcb_flush(m_connection);
                m_replies.erase(m_replies.begin() + static_cast<std::ptrdiff_t>(index));
                return;
            }
            const std::size_t count = std::min<std::size_t>(32 * 1024, reply.data.size() - reply.offset);
            xcb_change_property(m_connection, XCB_PROP_MODE_REPLACE, reply.requestor, reply.property, reply.target, 8, static_cast<std::uint32_t>(count), reply.data.data() + reply.offset);
            reply.offset += count;
            xcb_flush(m_connection);
        }

        std::string m_text;

        std::vector<xcb_atom_t> m_targets;

        std::vector<IncrReply> m_replies;

        std::thread m_thread;

        std::atomic<bool> m_running{false};

        bool m_refuse = false;

        bool m_owns = false;

        bool m_motion_sent = false;

        xcb_window_t m_motion_target = XCB_NONE;
    };

    // a second connection that reads CLIPBOARD from an owner, which the serving tests drive (§3.5)
    class TestSelectionRequestor final : public TestClipboardClient
    {
    public:
        std::string read(xcb_atom_t target) {
            if (!ready())
                return {};
            m_target = target;
            m_data.clear();
            m_done = false;
            m_refused = false;
            m_incr = false;
            xcb_delete_property(m_connection, m_window, m_atoms.property);
            xcb_convert_selection(m_connection, m_window, m_atoms.clipboard, target, m_atoms.property, XCB_CURRENT_TIME);
            xcb_flush(m_connection);
            int remaining = 500;
            while (!m_done && !m_refused && remaining > 0) {
                while (xcb_generic_event_t* event = xcb_poll_for_event(m_connection)) {
                    handle(event);
                    std::free(event);
                }
                if (m_done || m_refused)
                    break;
                pollfd display = {xcb_get_file_descriptor(m_connection), POLLIN, 0};
                (void)poll(&display, 1, 10);
                remaining -= 10;
            }
            xcb_delete_property(m_connection, m_window, m_atoms.property);
            xcb_flush(m_connection);
            return m_done ? m_data : std::string();
        }

        // report whether the last read was answered with a refusal, which a test asserts positively (§3.5)
        [[nodiscard]] bool refused() const { return m_refused; }

        std::vector<xcb_atom_t> read_targets() {
            const std::string raw = read(m_atoms.targets);
            std::vector<xcb_atom_t> atoms;
            for (std::size_t index = 0; index + sizeof(xcb_atom_t) <= raw.size(); index += sizeof(xcb_atom_t)) {
                xcb_atom_t atom = XCB_NONE;
                std::memcpy(&atom, raw.data() + index, sizeof(atom));
                atoms.push_back(atom);
            }
            return atoms;
        }

    private:
        void handle(xcb_generic_event_t* event) {
            const std::uint8_t type = event->response_type & 0x7Fu;
            if (type == XCB_SELECTION_NOTIFY) {
                const auto* notify = reinterpret_cast<xcb_selection_notify_event_t*>(event);
                if (notify->requestor != m_window || notify->selection != m_atoms.clipboard || notify->target != m_target)
                    return;
                // a refusal carries no property, which the read reports (§3.5)
                if (notify->property == XCB_NONE) {
                    m_refused = true;
                    return;
                }
                // a property other than the requested one belongs to another request (§3.5)
                if (notify->property != m_atoms.property)
                    return;
                read_initial();
                return;
            }
            if (type == XCB_PROPERTY_NOTIFY) {
                const auto* notify = reinterpret_cast<xcb_property_notify_event_t*>(event);
                if (notify->window != m_window || notify->atom != m_atoms.property || notify->state != XCB_PROPERTY_NEW_VALUE || !m_incr)
                    return;
                read_chunk();
            }
        }

        void read_initial() {
            const xcb_get_property_cookie_t type_cookie = xcb_get_property(m_connection, 0, m_window, m_atoms.property, XCB_GET_PROPERTY_TYPE_ANY, 0, 0);
            xcb_get_property_reply_t* type_reply = xcb_get_property_reply(m_connection, type_cookie, nullptr);
            if (type_reply == nullptr) {
                m_refused = true;
                return;
            }
            const xcb_atom_t type = type_reply->type;
            const std::uint32_t bytes = type_reply->bytes_after;
            std::free(type_reply);
            if (type == m_atoms.incr) {
                m_incr = true;
                xcb_delete_property(m_connection, m_window, m_atoms.property);
                xcb_flush(m_connection);
                return;
            }
            read_value(type, bytes);
            m_done = true;
        }

        void read_chunk() {
            const xcb_get_property_cookie_t type_cookie = xcb_get_property(m_connection, 0, m_window, m_atoms.property, XCB_GET_PROPERTY_TYPE_ANY, 0, 0);
            xcb_get_property_reply_t* type_reply = xcb_get_property_reply(m_connection, type_cookie, nullptr);
            if (type_reply == nullptr) {
                m_refused = true;
                return;
            }
            const xcb_atom_t type = type_reply->type;
            const std::uint32_t bytes = type_reply->bytes_after;
            std::free(type_reply);
            if (bytes == 0) {
                xcb_delete_property(m_connection, m_window, m_atoms.property);
                xcb_flush(m_connection);
                m_done = true;
                return;
            }
            read_value(type, bytes);
            xcb_delete_property(m_connection, m_window, m_atoms.property);
            xcb_flush(m_connection);
        }

        void read_value(xcb_atom_t type, std::uint32_t bytes) {
            const std::uint32_t units = (bytes + 3) / 4 + 1;
            const xcb_get_property_cookie_t cookie = xcb_get_property(m_connection, 0, m_window, m_atoms.property, type, 0, units);
            xcb_get_property_reply_t* reply = xcb_get_property_reply(m_connection, cookie, nullptr);
            if (reply == nullptr) {
                m_refused = true;
                return;
            }
            const int length = xcb_get_property_value_length(reply);
            const void* value = xcb_get_property_value(reply);
            if (length > 0 && value != nullptr)
                m_data.append(static_cast<const char*>(value), static_cast<std::size_t>(length));
            std::free(reply);
        }

        xcb_atom_t m_target = XCB_NONE;

        std::string m_data;

        bool m_done = false;

        bool m_refused = false;

        bool m_incr = false;
    };
} // namespace

TEST(X11Platform, CreatesShowsResizesAndClosesAWindow) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-window";
    options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert the window exists with a renderer handle, which the adapter reports (§5.3, §3.5)
    ASSERT_NE(window, nullptr);
    // act the window is shown
    window->show();
    // assert it is on screen and carries a valid native handle
    EXPECT_TRUE(window->visible());
    EXPECT_TRUE(window->native_handle().valid());
    const WindowMetrics shown = window->metrics();
    EXPECT_FLOAT_EQ(shown.logical_size.width, 240.0f);
    EXPECT_FLOAT_EQ(shown.logical_size.height, 160.0f);
    // act the window is resized, which the window manager applies
    window->set_size(Size{300.0f, 200.0f});
    // assert the requested extent is the one the window presents at
    EXPECT_FLOAT_EQ(window->metrics().logical_size.width, 300.0f);
    EXPECT_FLOAT_EQ(window->metrics().logical_size.height, 200.0f);
    // act the window is hidden
    window->hide();
    // assert it is off screen
    EXPECT_FALSE(window->visible());
    // act the window is closed, which takes the native window down
    window->close();
    // assert the handle reports the closed window
    EXPECT_FALSE(window->native_handle().valid());
}

TEST(X11Platform, AWindowCarriesTheApplicationIdAndIcon) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    ResourceFactory factory;
    std::vector<std::uint8_t> pixels(4u * 4u * 4u, 0);
    // the first pixel is premultiplied translucent, which the converter must recover to straight argb (§5.1)
    pixels[0] = 8;
    pixels[1] = 16;
    pixels[2] = 24;
    pixels[3] = 128;
    // the second pixel is opaque, so the unchanged channel path is covered too (§5.1)
    pixels[4] = 10;
    pixels[5] = 20;
    pixels[6] = 30;
    pixels[7] = 255;
    const std::shared_ptr<const ImageResource> image = factory.create_image(4, 4, ImageFormat::RGBA8, pixels);
    ASSERT_NE(image, nullptr);
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{image});
    WindowOptions options;
    options.title = "albor-x11-icon";
    options.size = Size{120.0f, 80.0f};
    options.application_id = "org.albor.tests.x11";
    options.icon = icons;
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    // the class carries the instance and the class name, which the launcher matches (§5.3)
    const xcb_get_property_cookie_t class_cookie = xcb_get_property(connection, 0, native->state->window, XCB_ATOM_WM_CLASS, XCB_GET_PROPERTY_TYPE_ANY, 0, 256);
    xcb_get_property_reply_t* class_reply = xcb_get_property_reply(connection, class_cookie, nullptr);
    ASSERT_NE(class_reply, nullptr);
    ASSERT_NE(class_reply->type, XCB_ATOM_NONE);
    const char* class_data = static_cast<const char*>(xcb_get_property_value(class_reply));
    const std::string expected_class = std::string("org.albor.tests.x11") + '\0' + "org.albor.tests.x11" + '\0';
    EXPECT_EQ(std::string(class_data, static_cast<std::size_t>(xcb_get_property_value_length(class_reply))), expected_class);
    std::free(class_reply);
    // the icon carries the extent and the argb pixel, which the manager reads (§5.1)
    const std::uint16_t icon_length = static_cast<std::uint16_t>(std::strlen("_NET_WM_ICON"));
    const xcb_intern_atom_cookie_t icon_atom_cookie = xcb_intern_atom(connection, 0, icon_length, "_NET_WM_ICON");
    xcb_intern_atom_reply_t* icon_atom = xcb_intern_atom_reply(connection, icon_atom_cookie, nullptr);
    ASSERT_NE(icon_atom, nullptr);
    const xcb_get_property_cookie_t icon_cookie = xcb_get_property(connection, 0, native->state->window, icon_atom->atom, XCB_ATOM_CARDINAL, 0, 1024);
    xcb_get_property_reply_t* icon_reply = xcb_get_property_reply(connection, icon_cookie, nullptr);
    ASSERT_NE(icon_reply, nullptr);
    ASSERT_NE(icon_reply->type, XCB_ATOM_NONE);
    ASSERT_EQ(icon_reply->format, 32);
    ASSERT_GE(xcb_get_property_value_length(icon_reply), static_cast<int>(4u * sizeof(std::uint32_t)));
    const auto* values = static_cast<const std::uint32_t*>(xcb_get_property_value(icon_reply));
    EXPECT_EQ(values[0], 4u);
    EXPECT_EQ(values[1], 4u);
    // the translucent pixel is recovered to 8/16/24 straight channels under alpha 128 (§5.1)
    EXPECT_EQ(values[2], 0x80102030u);
    // the opaque pixel keeps its channels under alpha 255 (§5.1)
    EXPECT_EQ(values[3], 0xFF0A141Eu);
    std::free(icon_atom);
    std::free(icon_reply);
}

TEST(X11Platform, AWindowWithoutAnIdentityOrIconSetsNoProperties) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-default-identity";
    options.size = Size{120.0f, 80.0f};
    // an empty set is no icon, which writes no property (§5.1)
    options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{});
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    // the class is absent, because no identity was configured (§5.3)
    const xcb_get_property_cookie_t class_cookie = xcb_get_property(connection, 0, native->state->window, XCB_ATOM_WM_CLASS, XCB_GET_PROPERTY_TYPE_ANY, 0, 256);
    xcb_get_property_reply_t* class_reply = xcb_get_property_reply(connection, class_cookie, nullptr);
    ASSERT_NE(class_reply, nullptr);
    EXPECT_EQ(class_reply->type, XCB_ATOM_NONE);
    std::free(class_reply);
    // the icon is absent, because no icon was configured (§5.1)
    const std::uint16_t icon_length = static_cast<std::uint16_t>(std::strlen("_NET_WM_ICON"));
    const xcb_intern_atom_cookie_t icon_atom_cookie = xcb_intern_atom(connection, 0, icon_length, "_NET_WM_ICON");
    xcb_intern_atom_reply_t* icon_atom = xcb_intern_atom_reply(connection, icon_atom_cookie, nullptr);
    ASSERT_NE(icon_atom, nullptr);
    const xcb_get_property_cookie_t icon_cookie = xcb_get_property(connection, 0, native->state->window, icon_atom->atom, XCB_ATOM_CARDINAL, 0, 1024);
    xcb_get_property_reply_t* icon_reply = xcb_get_property_reply(connection, icon_cookie, nullptr);
    ASSERT_NE(icon_reply, nullptr);
    EXPECT_EQ(icon_reply->type, XCB_ATOM_NONE);
    std::free(icon_atom);
    std::free(icon_reply);
}

TEST(X11Platform, APopupCarriesNoApplicationIdOrIcon) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // an owner is what a transient surface anchors to (§5.1)
    WindowOptions owner_options;
    owner_options.title = "albor-x11-popup-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    // an identity and an icon a menu must not write, because a popup is never grouped (§5.1, §5.3)
    ResourceFactory factory;
    const std::vector<std::uint8_t> pixels(4u * 4u * 4u, 0);
    const std::shared_ptr<const ImageResource> image = factory.create_image(4, 4, ImageFormat::RGBA8, pixels);
    ASSERT_NE(image, nullptr);
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{image});
    WindowOptions options;
    options.role = WindowRole::Popup;
    options.title = "albor-x11-popup-icon";
    options.size = Size{120.0f, 80.0f};
    options.native_parent = owner->native_window_handle();
    options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    options.application_id = "org.albor.tests.popup";
    options.icon = icons;
    // act
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(options);
    // assert
    ASSERT_NE(popup, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    // the class is absent, because a popup is never grouped (§5.3)
    const xcb_get_property_cookie_t class_cookie = xcb_get_property(connection, 0, native->state->window, XCB_ATOM_WM_CLASS, XCB_GET_PROPERTY_TYPE_ANY, 0, 256);
    xcb_get_property_reply_t* class_reply = xcb_get_property_reply(connection, class_cookie, nullptr);
    ASSERT_NE(class_reply, nullptr);
    EXPECT_EQ(class_reply->type, XCB_ATOM_NONE);
    std::free(class_reply);
    // the icon is absent, because a borderless surface never shows one (§5.1)
    const std::uint16_t icon_length = static_cast<std::uint16_t>(std::strlen("_NET_WM_ICON"));
    const xcb_intern_atom_cookie_t icon_atom_cookie = xcb_intern_atom(connection, 0, icon_length, "_NET_WM_ICON");
    xcb_intern_atom_reply_t* icon_atom = xcb_intern_atom_reply(connection, icon_atom_cookie, nullptr);
    ASSERT_NE(icon_atom, nullptr);
    const xcb_get_property_cookie_t icon_cookie = xcb_get_property(connection, 0, native->state->window, icon_atom->atom, XCB_ATOM_CARDINAL, 0, 1024);
    xcb_get_property_reply_t* icon_reply = xcb_get_property_reply(connection, icon_cookie, nullptr);
    ASSERT_NE(icon_reply, nullptr);
    EXPECT_EQ(icon_reply->type, XCB_ATOM_NONE);
    std::free(icon_atom);
    std::free(icon_reply);
}

TEST(X11Platform, ClosesOnTheWindowManagerDeleteProtocol) {
    // arrange a shown window and the delete atoms a window manager sends (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-close";
    options.size = Size{120.0f, 80.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    X11TestListener listener;
    window->set_listener(&listener);
    window->show();
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    const std::uint16_t protocols_length = static_cast<std::uint16_t>(std::strlen("WM_PROTOCOLS"));
    const xcb_intern_atom_cookie_t protocols_cookie = xcb_intern_atom(native->state->connection, 0, protocols_length, "WM_PROTOCOLS");
    xcb_intern_atom_reply_t* protocols = xcb_intern_atom_reply(native->state->connection, protocols_cookie, nullptr);
    ASSERT_NE(protocols, nullptr);
    const std::uint16_t delete_length = static_cast<std::uint16_t>(std::strlen("WM_DELETE_WINDOW"));
    const xcb_intern_atom_cookie_t delete_cookie = xcb_intern_atom(native->state->connection, 0, delete_length, "WM_DELETE_WINDOW");
    xcb_intern_atom_reply_t* delete_window = xcb_intern_atom_reply(native->state->connection, delete_cookie, nullptr);
    ASSERT_NE(delete_window, nullptr);
    xcb_client_message_event_t message{};
    message.response_type = XCB_CLIENT_MESSAGE;
    message.format = 32;
    message.window = native->state->window;
    message.type = protocols->atom;
    message.data.data32[0] = delete_window->atom;
    // act the window manager asks the window to close
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&message));
    // assert the listener was consulted, the window went down and the framework was told (§5.2)
    EXPECT_EQ(listener.close_requests, 1u);
    EXPECT_EQ(listener.closed, 1u);
    EXPECT_FALSE(window->native_handle().valid());
    std::free(protocols);
    std::free(delete_window);
}

TEST(X11Platform, MapsTheMenuKeysym) {
    // act, assert the menu key maps onto the portable name, which the popup keys depend on (§8.3)
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_MENU), Key::Menu);
}

TEST(X11Platform, MapsKeysButtonsAndWheelFromXcbEvents) {
    // arrange a shown window and the raw events an x server sends (§8.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-input";
    options.size = Size{120.0f, 80.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    X11TestListener listener;
    window->set_listener(&listener);
    window->show();
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_key_press_event_t key{};
    key.response_type = XCB_KEY_PRESS;
    key.detail = 38;
    key.event = native->state->window;
    // act a plain letter press and release
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&key));
    key.response_type = XCB_KEY_RELEASE;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&key));
    // assert the key, the character it types and its release reach the portable set (§8.3)
    ASSERT_EQ(listener.events.size(), 3u);
    EXPECT_EQ(listener.events[0].kind, EventKind::KeyDown);
    EXPECT_EQ(listener.events[0].key, Key::A);
    EXPECT_EQ(listener.events[1].kind, EventKind::TextInput);
    EXPECT_EQ(listener.events[1].text, "a");
    EXPECT_EQ(listener.events[2].kind, EventKind::KeyUp);
    // act a primary press and release at one point
    xcb_button_press_event_t button{};
    button.response_type = XCB_BUTTON_PRESS;
    button.detail = 1;
    button.event = native->state->window;
    button.event_x = 10;
    button.event_y = 20;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&button));
    button.response_type = XCB_BUTTON_RELEASE;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&button));
    // assert the pointer pair carries the logical position and the primary button
    ASSERT_EQ(listener.events.size(), 5u);
    EXPECT_EQ(listener.events[3].kind, EventKind::PointerDown);
    EXPECT_EQ(listener.events[3].button, PointerButton::Left);
    // the server reports device pixels, which the resolved scale turns into the logical point (AD-27)
    const float scale = window->metrics().scale_factor;
    EXPECT_NEAR(listener.events[3].position.x, 10.0f / scale, 0.01f);
    EXPECT_NEAR(listener.events[3].position.y, 20.0f / scale, 0.01f);
    EXPECT_EQ(listener.events[4].kind, EventKind::PointerUp);
    // act one wheel notch and its release, which carries no portable event
    button.response_type = XCB_BUTTON_PRESS;
    button.detail = 4;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&button));
    button.response_type = XCB_BUTTON_RELEASE;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&button));
    // assert the notch is one wheel event and the release adds nothing
    ASSERT_EQ(listener.events.size(), 6u);
    EXPECT_EQ(listener.events[5].kind, EventKind::Wheel);
    EXPECT_FLOAT_EQ(listener.events[5].scroll, 1.0f);
}

TEST(X11Platform, ReportsARequestedFrame) {
    // arrange a shown window
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-frame";
    options.size = Size{120.0f, 80.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    // act the window asks for another frame
    window->request_frame();
    // assert the request is recorded until the loop draws it (§4.3)
    EXPECT_TRUE(window->frame_requested());
    // act the window is hidden
    window->hide();
    // assert a hidden window has no frame to draw, which the other adapters also clear (§4.3)
    EXPECT_FALSE(window->frame_requested());
    // act the window is shown and asks again, then closed
    window->show();
    window->request_frame();
    window->close();
    // assert a closed window has no frame to draw either (§4.3)
    EXPECT_FALSE(window->frame_requested());
}

TEST(X11Platform, MapsTheDeviceScaleOntoPixelsAndLogicalInput) {
    // arrange a hidpi session, which the adapter resolves once per window (AD-27)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    setenv("GDK_SCALE", "2", 1);
    WindowOptions options;
    options.title = "albor-x11-scale";
    options.size = Size{120.0f, 80.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    unsetenv("GDK_SCALE");
    ASSERT_NE(window, nullptr);
    // assert the logical request became the device extent the server sizes in (AD-27)
    const WindowMetrics metrics = window->metrics();
    EXPECT_FLOAT_EQ(metrics.scale_factor, 2.0f);
    EXPECT_FLOAT_EQ(metrics.logical_size.width, 120.0f);
    EXPECT_FLOAT_EQ(metrics.pixel_size.width, 240.0f);
    EXPECT_FLOAT_EQ(metrics.pixel_size.height, 160.0f);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_get_geometry_cookie_t geometry_cookie = xcb_get_geometry(native->state->connection, native->state->window);
    xcb_get_geometry_reply_t* geometry = xcb_get_geometry_reply(native->state->connection, geometry_cookie, nullptr);
    ASSERT_NE(geometry, nullptr);
    // assert the native window carries the device extent, which is what the renderer presents (AD-27)
    EXPECT_EQ(geometry->width, 240);
    EXPECT_EQ(geometry->height, 160);
    std::free(geometry);
    // act a motion and a press arrive in device pixels, which the framework reads in logical units (AD-27)
    X11TestListener listener;
    window->set_listener(&listener);
    xcb_motion_notify_event_t motion{};
    motion.response_type = XCB_MOTION_NOTIFY;
    motion.event = native->state->window;
    motion.event_x = 100;
    motion.event_y = 50;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&motion));
    xcb_button_press_event_t press{};
    press.response_type = XCB_BUTTON_PRESS;
    press.event = native->state->window;
    press.detail = 1;
    press.event_x = 20;
    press.event_y = 10;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert both positions were divided by the resolved scale (AD-27)
    ASSERT_EQ(listener.events.size(), 2u);
    EXPECT_FLOAT_EQ(listener.events[0].position.x, 50.0f);
    EXPECT_FLOAT_EQ(listener.events[0].position.y, 25.0f);
    EXPECT_FLOAT_EQ(listener.events[1].position.x, 10.0f);
    EXPECT_FLOAT_EQ(listener.events[1].position.y, 5.0f);
    // act the window manager reports a configure in device pixels (AD-27)
    xcb_configure_notify_event_t configure{};
    configure.response_type = XCB_CONFIGURE_NOTIFY;
    configure.event = native->state->window;
    configure.window = native->state->window;
    configure.width = 200;
    configure.height = 100;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&configure));
    // assert the reported logical extent divides the scale out, which the layout measures against (AD-27)
    EXPECT_FLOAT_EQ(window->metrics().logical_size.width, 100.0f);
    EXPECT_FLOAT_EQ(window->metrics().logical_size.height, 50.0f);
    EXPECT_FLOAT_EQ(window->metrics().pixel_size.width, 200.0f);
}

TEST(X11Platform, CreatesAPopupAsAnUndecoratedTransientAtItsAnchor) {
    // arrange a shown owner, which the popup anchors to (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-popup-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    // the owner is kept unmapped, because a window manager places a mapped owner on its own (§5.1)
    xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(owner_native->state->connection)).data;
    xcb_translate_coordinates_cookie_t owner_cookie = xcb_translate_coordinates(owner_native->state->connection, owner_native->state->window, screen->root, 0, 0);
    xcb_translate_coordinates_reply_t* owner_origin = xcb_translate_coordinates_reply(owner_native->state->connection, owner_cookie, nullptr);
    ASSERT_NE(owner_origin, nullptr);
    const std::int16_t owner_x = owner_origin->dst_x;
    const std::int16_t owner_y = owner_origin->dst_y;
    std::free(owner_origin);
    WindowOptions popup_options;
    popup_options.title = "albor-x11-popup";
    popup_options.size = Size{120.0f, 80.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    // assert the display capability decides the alpha and the margin the popup reports (§5.2)
    const bool alpha = popup->popup_presents_alpha();
    EXPECT_EQ(popup->metrics().translucent, alpha);
    EXPECT_FLOAT_EQ(popup->popup_shadow_inset(), alpha ? POPUP_CONTENT_INSET : 0.0f);
    X11TestListener listener;
    popup->set_listener(&listener);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    // act the popup is shown
    popup->show();
    ASSERT_TRUE(popup->visible());
    // assert the window manager never manages it, which an override redirect window says (§5.1)
    xcb_get_window_attributes_cookie_t attributes_cookie = xcb_get_window_attributes(popup_native->state->connection, popup_native->state->window);
    xcb_get_window_attributes_reply_t* attributes = xcb_get_window_attributes_reply(popup_native->state->connection, attributes_cookie, nullptr);
    ASSERT_NE(attributes, nullptr);
    EXPECT_TRUE(attributes->override_redirect);
    std::free(attributes);
    // assert the popup hangs under the trigger, which keeps the current selection visible (§5.1)
    xcb_get_geometry_cookie_t popup_geometry_cookie = xcb_get_geometry(popup_native->state->connection, popup_native->state->window);
    xcb_get_geometry_reply_t* popup_geometry = xcb_get_geometry_reply(popup_native->state->connection, popup_geometry_cookie, nullptr);
    ASSERT_NE(popup_geometry, nullptr);
    // the placement names device pixels, which the resolved scale turns the logical anchor into (AD-27)
    const float scale = popup->metrics().scale_factor;
    const auto pixels = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    EXPECT_EQ(popup_geometry->x, static_cast<std::int16_t>(owner_x + pixels(10.0)));
    EXPECT_EQ(popup_geometry->y, static_cast<std::int16_t>(owner_y + pixels(20.0) + pixels(24.0)));
    EXPECT_EQ(popup_geometry->width, static_cast<std::uint16_t>(pixels(120.0)));
    EXPECT_EQ(popup_geometry->height, static_cast<std::uint16_t>(pixels(80.0)));
    std::free(popup_geometry);
    // act a second popup anchors at the screen bottom, where there is no room below it (§5.1)
    WindowOptions flipped_options = popup_options;
    flipped_options.anchor = Rect{.x = 10.0f, .y = 1000.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> flipped = PlatformWindow::create(flipped_options);
    ASSERT_NE(flipped, nullptr);
    const auto* flipped_native = static_cast<const x11::X11NativeSurface*>(flipped->native_handle().object());
    ASSERT_NE(flipped_native, nullptr);
    flipped->show();
    xcb_get_geometry_cookie_t flipped_cookie = xcb_get_geometry(flipped_native->state->connection, flipped_native->state->window);
    xcb_get_geometry_reply_t* flipped_geometry = xcb_get_geometry_reply(flipped_native->state->connection, flipped_cookie, nullptr);
    ASSERT_NE(flipped_geometry, nullptr);
    // assert the popup flipped above the trigger rather than run off the screen (§5.1)
    EXPECT_EQ(flipped_geometry->y, static_cast<std::int16_t>(owner_y + pixels(1000.0) - pixels(80.0)));
    std::free(flipped_geometry);
    flipped->close();
    // act a press arrives outside the popup, which the grab routes to it (§5.1)
    xcb_button_press_event_t outside{};
    outside.response_type = XCB_BUTTON_PRESS;
    outside.event = popup_native->state->window;
    outside.detail = 1;
    outside.event_x = static_cast<std::int16_t>(-5);
    outside.event_y = static_cast<std::int16_t>(-5);
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&outside));
    // assert the popup left the screen and the framework was told, so the control closes (§5.1)
    EXPECT_FALSE(popup->visible());
    EXPECT_EQ(listener.closed, 1u);
}

TEST(X11Platform, APopupPresentsAlphaWhenACompositorAndArgbVisualExist) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions selection_options;
    selection_options.title = "albor-x11-alpha-selection";
    selection_options.size = Size{120.0f, 80.0f};
    const std::unique_ptr<PlatformWindow> selection_owner = PlatformWindow::create(selection_options);
    ASSERT_NE(selection_owner, nullptr);
    const auto* selection_native = static_cast<const x11::X11NativeSurface*>(selection_owner->native_handle().object());
    ASSERT_NE(selection_native, nullptr);
    ASSERT_NE(selection_native->state, nullptr);
    xcb_connection_t* connection = selection_native->state->connection;
    // the window root names the screen index the selection atom carries, which is not always zero (§5.2)
    xcb_get_geometry_cookie_t screen_geometry_cookie = xcb_get_geometry(connection, selection_native->state->window);
    xcb_get_geometry_reply_t* screen_geometry = xcb_get_geometry_reply(connection, screen_geometry_cookie, nullptr);
    ASSERT_NE(screen_geometry, nullptr);
    xcb_screen_iterator_t roots = xcb_setup_roots_iterator(xcb_get_setup(connection));
    xcb_screen_t* screen = roots.data;
    int screen_index = 0;
    for (; roots.rem != 0; xcb_screen_next(&roots), screen_index++) {
        // the root the window reports names the screen the adapter reads (§5.2)
        if (roots.data->root == screen_geometry->root) {
            screen = roots.data;
            break;
        }
    }
    std::free(screen_geometry);
    ASSERT_NE(screen, nullptr);
    // the compositor selection is read first, because a real manager must not be displaced (§5.2)
    const std::string atom_name = "_NET_WM_CM_S" + std::to_string(screen_index);
    const xcb_intern_atom_cookie_t atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(atom_name.size()), atom_name.c_str());
    xcb_intern_atom_reply_t* atom_reply = xcb_intern_atom_reply(connection, atom_cookie, nullptr);
    ASSERT_NE(atom_reply, nullptr);
    const xcb_atom_t compositor_atom = atom_reply->atom;
    std::free(atom_reply);
    const xcb_get_selection_owner_cookie_t selection_cookie = xcb_get_selection_owner(connection, compositor_atom);
    xcb_get_selection_owner_reply_t* selection = xcb_get_selection_owner_reply(connection, selection_cookie, nullptr);
    ASSERT_NE(selection, nullptr);
    const xcb_window_t previous_owner = selection->owner;
    std::free(selection);
    // the selection is claimed only when no manager owns it, which leaves a real compositor in place (§5.2)
    const bool claimed = previous_owner == XCB_NONE;
    if (claimed) {
        // the selection window holds the compositor selection, which is all the adapter reads (§5.2)
        xcb_set_selection_owner(connection, selection_native->state->window, compositor_atom, XCB_CURRENT_TIME);
        // the request is flushed, because the owner and popup creation read the selection next (§5.2)
        xcb_flush(connection);
    }
    // act the popup owner is created after the compositor exists, which is the order a real session follows (§5.1)
    WindowOptions owner_options;
    owner_options.title = "albor-x11-alpha-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    ASSERT_NE(owner_native->state, nullptr);
    // act the popup asks for the margin a soft cast needs, which the display must present with alpha (§5.2)
    WindowOptions popup_options;
    popup_options.title = "albor-x11-alpha-popup";
    popup_options.size = Size{180.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    // a display without a 32-bit visual keeps the opaque fallback, which the suite reports rather than passing (§5.2)
    if (!popup->popup_presents_alpha()) {
        // the claimed selection is released, because the test leaves the display as it found it (§5.2)
        if (claimed) {
            // the owner window gives the selection back, which no compositor needs after the test (§5.2)
            xcb_set_selection_owner(connection, XCB_NONE, compositor_atom, XCB_CURRENT_TIME);
            // the release is flushed before the windows go away (§5.2)
            xcb_flush(connection);
        }
        GTEST_SKIP() << "no 32-bit visual on this display";
    }
    // assert the popup reports the grant and the margin the card's cast needs (§5.2)
    EXPECT_TRUE(popup->popup_presents_alpha());
    EXPECT_TRUE(popup->metrics().translucent);
    EXPECT_FLOAT_EQ(popup->popup_shadow_inset(), POPUP_CONTENT_INSET);
    // assert the ordinary owner reports the display capability but never presents alpha itself (§5.2)
    EXPECT_TRUE(owner->popup_presents_alpha());
    EXPECT_FALSE(owner->metrics().translucent);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    ASSERT_NE(popup_native->state, nullptr);
    // assert the popup window took the 32-bit depth, which is the visual the compositor blends (§5.2)
    xcb_get_geometry_cookie_t popup_geometry_cookie = xcb_get_geometry(connection, popup_native->state->window);
    xcb_get_geometry_reply_t* popup_geometry = xcb_get_geometry_reply(connection, popup_geometry_cookie, nullptr);
    ASSERT_NE(popup_geometry, nullptr);
    EXPECT_EQ(popup_geometry->depth, 32);
    std::free(popup_geometry);
    // assert the popup visual and colormap are the argb pair rather than the root pair (§5.2)
    xcb_get_window_attributes_cookie_t attributes_cookie = xcb_get_window_attributes(connection, popup_native->state->window);
    xcb_get_window_attributes_reply_t* attributes = xcb_get_window_attributes_reply(connection, attributes_cookie, nullptr);
    ASSERT_NE(attributes, nullptr);
    EXPECT_NE(attributes->visual, screen->root_visual);
    EXPECT_NE(attributes->colormap, XCB_NONE);
    const xcb_visualid_t popup_visual_id = attributes->visual;
    std::free(attributes);
    // assert the chosen visual carries the 8:8:8 masks, whose top byte is the alpha channel (§5.2)
    xcb_visualtype_t* popup_visual = nullptr;
    xcb_depth_iterator_t depths = xcb_screen_allowed_depths_iterator(screen);
    for (; depths.rem != 0 && popup_visual == nullptr; xcb_depth_next(&depths)) {
        // the visuals inside the depth are walked, because the window names one of them (§5.2)
        xcb_visualtype_iterator_t visuals = xcb_depth_visuals_iterator(depths.data);
        for (; visuals.rem != 0; xcb_visualtype_next(&visuals)) {
            // the match is the visual the popup window reports (§5.2)
            if (visuals.data->visual_id == popup_visual_id) {
                popup_visual = visuals.data;
                break;
            }
        }
    }
    ASSERT_NE(popup_visual, nullptr);
    EXPECT_EQ(popup_visual->red_mask, 0xFF0000u);
    EXPECT_EQ(popup_visual->green_mask, 0xFF00u);
    EXPECT_EQ(popup_visual->blue_mask, 0xFFu);
    // assert the ordinary window kept the root depth, because alpha is a popup capability only (§5.2)
    xcb_get_geometry_cookie_t owner_geometry_cookie = xcb_get_geometry(connection, owner_native->state->window);
    xcb_get_geometry_reply_t* owner_geometry = xcb_get_geometry_reply(connection, owner_geometry_cookie, nullptr);
    ASSERT_NE(owner_geometry, nullptr);
    EXPECT_EQ(owner_geometry->depth, screen->root_depth);
    std::free(owner_geometry);
    // act the popup is shown, which maps the 32-bit surface before its first frame (§5.1)
    popup->show();
    ASSERT_TRUE(popup->visible());
    // assert the initial pixel is transparent, which removes the black flash before the first frame (§5.2)
    xcb_get_image_cookie_t image_cookie = xcb_get_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, popup_native->state->window, 0, 0, 1, 1, std::numeric_limits<std::uint32_t>::max());
    xcb_generic_error_t* image_error = nullptr;
    xcb_get_image_reply_t* image = xcb_get_image_reply(connection, image_cookie, &image_error);
    ASSERT_NE(image, nullptr);
    ASSERT_GE(xcb_get_image_data_length(image), 4);
    const auto* first_pixel = reinterpret_cast<const std::uint32_t*>(xcb_get_image_data(image));
    EXPECT_EQ((*first_pixel >> 24) & 0xFFu, 0u);
    std::free(image);
    std::free(image_error);
    // act the popup is resized, which reprocesses the metrics on the configure path (§5.2)
    popup->set_size(Size{160.0f + POPUP_CONTENT_INSET * 2.0f, 70.0f + POPUP_CONTENT_INSET * 2.0f});
    // assert the alpha grant survives the resize, because a configure must not wipe it (§5.2)
    EXPECT_TRUE(popup->metrics().translucent);
    EXPECT_TRUE(popup->popup_presents_alpha());
    // act the owner moves, which the popup follows on its next show (§5.1)
    const std::uint32_t moved[] = {200, 120};
    xcb_configure_window(connection, owner_native->state->window, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y, moved);
    xcb_flush(connection);
    popup->hide();
    popup->show();
    // assert the reopened popup still presents alpha, which keeps the margin after a move (§5.2)
    EXPECT_TRUE(popup->metrics().translucent);
    EXPECT_FLOAT_EQ(popup->popup_shadow_inset(), POPUP_CONTENT_INSET);
    // assert the reopened popup still carries a transparent corner, which an opaque surface would not (§5.2)
    xcb_get_image_cookie_t reopened_cookie = xcb_get_image(connection, XCB_IMAGE_FORMAT_Z_PIXMAP, popup_native->state->window, 0, 0, 1, 1, std::numeric_limits<std::uint32_t>::max());
    xcb_get_image_reply_t* reopened = xcb_get_image_reply(connection, reopened_cookie, nullptr);
    ASSERT_NE(reopened, nullptr);
    ASSERT_GE(xcb_get_image_data_length(reopened), 4);
    const auto* reopened_pixel = reinterpret_cast<const std::uint32_t*>(xcb_get_image_data(reopened));
    EXPECT_EQ((*reopened_pixel >> 24) & 0xFFu, 0u);
    std::free(reopened);
    // cleanup the claimed selection is released, and both windows leave the display (§5.2)
    if (claimed) {
        // the owner window gives the selection back, which restores the compositor-free display (§5.2)
        xcb_set_selection_owner(connection, XCB_NONE, compositor_atom, XCB_CURRENT_TIME);
        // the release is flushed before the windows are destroyed (§5.2)
        xcb_flush(connection);
    }
    popup->close();
    owner->close();
    selection_owner->close();
}

TEST(X11Platform, APopupStaysOpaqueWithoutACompositor) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-opaque-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    ASSERT_NE(owner_native->state, nullptr);
    xcb_connection_t* connection = owner_native->state->connection;
    // the window root names the screen index the selection atom carries, which is not always zero (§5.2)
    xcb_get_geometry_cookie_t screen_geometry_cookie = xcb_get_geometry(connection, owner_native->state->window);
    xcb_get_geometry_reply_t* screen_geometry = xcb_get_geometry_reply(connection, screen_geometry_cookie, nullptr);
    ASSERT_NE(screen_geometry, nullptr);
    xcb_screen_iterator_t roots = xcb_setup_roots_iterator(xcb_get_setup(connection));
    xcb_screen_t* screen = roots.data;
    int screen_index = 0;
    for (; roots.rem != 0; xcb_screen_next(&roots), screen_index++) {
        // the root the window reports names the screen the adapter reads (§5.2)
        if (roots.data->root == screen_geometry->root) {
            screen = roots.data;
            break;
        }
    }
    std::free(screen_geometry);
    ASSERT_NE(screen, nullptr);
    // the compositor selection is read first, because a managed display cannot prove the fallback (§5.2)
    const std::string atom_name = "_NET_WM_CM_S" + std::to_string(screen_index);
    const xcb_intern_atom_cookie_t atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(atom_name.size()), atom_name.c_str());
    xcb_intern_atom_reply_t* atom_reply = xcb_intern_atom_reply(connection, atom_cookie, nullptr);
    ASSERT_NE(atom_reply, nullptr);
    const xcb_atom_t compositor_atom = atom_reply->atom;
    std::free(atom_reply);
    const xcb_get_selection_owner_cookie_t selection_cookie = xcb_get_selection_owner(connection, compositor_atom);
    xcb_get_selection_owner_reply_t* selection = xcb_get_selection_owner_reply(connection, selection_cookie, nullptr);
    ASSERT_NE(selection, nullptr);
    const bool managed = selection->owner != XCB_NONE;
    std::free(selection);
    // a display with a compositor owns the alpha path, so the fallback is reported rather than guessed (§5.2)
    if (managed)
        GTEST_SKIP() << "a compositor owns the display";
    // act a popup is created on a compositor-free display, which is the Xvfb runner (§5.2)
    WindowOptions popup_options;
    popup_options.title = "albor-x11-opaque-popup";
    popup_options.size = Size{120.0f, 80.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    // assert the fallback reports no alpha and reserves no margin, which keeps the card on the whole surface (§5.2)
    EXPECT_FALSE(popup->popup_presents_alpha());
    EXPECT_FALSE(popup->metrics().translucent);
    EXPECT_FLOAT_EQ(popup->popup_shadow_inset(), 0.0f);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    ASSERT_NE(popup_native->state, nullptr);
    // assert the fallback window kept the root depth determined by the display (§5.2)
    xcb_get_geometry_cookie_t popup_geometry_cookie = xcb_get_geometry(connection, popup_native->state->window);
    xcb_get_geometry_reply_t* popup_geometry = xcb_get_geometry_reply(connection, popup_geometry_cookie, nullptr);
    ASSERT_NE(popup_geometry, nullptr);
    EXPECT_EQ(popup_geometry->depth, screen->root_depth);
    std::free(popup_geometry);
    // assert the fallback window kept the root visual rather than requesting an argb one (§5.2)
    xcb_get_window_attributes_cookie_t attributes_cookie = xcb_get_window_attributes(connection, popup_native->state->window);
    xcb_get_window_attributes_reply_t* attributes = xcb_get_window_attributes_reply(connection, attributes_cookie, nullptr);
    ASSERT_NE(attributes, nullptr);
    EXPECT_EQ(attributes->visual, screen->root_visual);
    std::free(attributes);
    // act the opaque popup is shown, which proves the degraded display still offers a usable menu (§5.2)
    popup->show();
    // assert the popup is on screen even though no compositor blends it (§5.2)
    EXPECT_TRUE(popup->visible());
    // assert the server mapped the window, which the flag alone cannot prove (§5.2)
    xcb_get_window_attributes_cookie_t shown_cookie = xcb_get_window_attributes(connection, popup_native->state->window);
    xcb_get_window_attributes_reply_t* shown = xcb_get_window_attributes_reply(connection, shown_cookie, nullptr);
    ASSERT_NE(shown, nullptr);
    EXPECT_EQ(shown->map_state, XCB_MAP_STATE_VIEWABLE);
    std::free(shown);
    // cleanup both windows leave the display (§5.2)
    popup->close();
    owner->close();
}

TEST(X11Platform, ACardInsetPlacesThePopupAroundItsCard) {
    // arrange a shown owner and a popup whose card reserves a cast margin (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-inset-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    // the owner is shown, so the window manager has finished placing it before the popup is measured (§5.1)
    owner->show();
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(owner_native->state->connection)).data;
    const auto owner_origin = [owner_native, screen] {
        const xcb_translate_coordinates_cookie_t cookie = xcb_translate_coordinates(owner_native->state->connection, owner_native->state->window, screen->root, 0, 0);
        xcb_translate_coordinates_reply_t* reply = xcb_translate_coordinates_reply(owner_native->state->connection, cookie, nullptr);
        const Point origin{static_cast<float>(reply == nullptr ? 0 : reply->dst_x), static_cast<float>(reply == nullptr ? 0 : reply->dst_y)};
        std::free(reply);
        return origin;
    };
    // the manager reparents a fresh toplevel asynchronously, so its origin is read until it holds still (§5.1)
    Point placed = owner_origin();
    int stable = 0;
    for (int attempt = 0; attempt < 100 && stable < 5; attempt++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const Point settled = owner_origin();
        stable = settled == placed ? stable + 1 : 0;
        placed = settled;
    }
    const float inset = POPUP_CONTENT_INSET;
    WindowOptions popup_options;
    popup_options.title = "albor-x11-inset-popup";
    popup_options.size = Size{120.0f + inset * 2.0f, 80.0f + inset * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = inset;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    // act
    popup->show();
    ASSERT_TRUE(popup->visible());
    // a window manager may move a fresh toplevel, which no absolute placement can predict, so that host skips (§5.1)
    if (!(owner_origin() == placed))
        GTEST_SKIP() << "a window manager moved the owner while the popup opened";
    xcb_get_geometry_cookie_t geometry_cookie = xcb_get_geometry(popup_native->state->connection, popup_native->state->window);
    xcb_get_geometry_reply_t* geometry = xcb_get_geometry_reply(popup_native->state->connection, geometry_cookie, nullptr);
    ASSERT_NE(geometry, nullptr);
    const auto owner_x = static_cast<std::int16_t>(placed.x);
    const auto owner_y = static_cast<std::int16_t>(placed.y);
    // the placement is expressed in device pixels, which the resolved scale turns the anchor into (AD-27)
    const float scale = popup->metrics().scale_factor;
    const auto pixels = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    const std::int16_t margin = pixels(static_cast<double>(inset));
    // assert the window starts one margin above and left of the anchor, so the card hangs under it (§5.2)
    EXPECT_EQ(geometry->x, std::max<std::int16_t>(0, static_cast<std::int16_t>(owner_x + pixels(10.0) - margin)));
    EXPECT_EQ(geometry->y, static_cast<std::int16_t>(owner_y + pixels(20.0) + pixels(24.0) - margin));
    // assert the surface is the card plus its margin on both axes (§5.2)
    EXPECT_EQ(geometry->width, static_cast<std::uint16_t>(pixels(120.0 + static_cast<double>(inset) * 2.0)));
    EXPECT_EQ(geometry->height, static_cast<std::uint16_t>(pixels(80.0 + static_cast<double>(inset) * 2.0)));
    std::free(geometry);
    // act a second popup anchors near the screen bottom, where there is no room below it (§5.1)
    WindowOptions flipped_options = popup_options;
    flipped_options.anchor = Rect{.x = 10.0f, .y = 1000.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> flipped = PlatformWindow::create(flipped_options);
    ASSERT_NE(flipped, nullptr);
    const auto* flipped_native = static_cast<const x11::X11NativeSurface*>(flipped->native_handle().object());
    ASSERT_NE(flipped_native, nullptr);
    flipped->show();
    xcb_get_geometry_cookie_t flipped_cookie = xcb_get_geometry(flipped_native->state->connection, flipped_native->state->window);
    xcb_get_geometry_reply_t* flipped_geometry = xcb_get_geometry_reply(flipped_native->state->connection, flipped_cookie, nullptr);
    ASSERT_NE(flipped_geometry, nullptr);
    // assert the flipped card ends flush on the trigger top, which the margin shifts out again (§5.2)
    const std::int16_t flipped_height = pixels(80.0 + static_cast<double>(inset) * 2.0);
    EXPECT_EQ(flipped_geometry->y, static_cast<std::int16_t>(std::max<std::int32_t>(0, owner_y + pixels(1000.0) - flipped_height + margin)));
    std::free(flipped_geometry);
    flipped->close();
    popup->close();
}

TEST(X11Platform, APressInTheCastMarginOverTheTriggerReachesTheOwner) {
    // arrange a shown owner whose trigger the popup margin covers, and a popup that reserved it (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-forward-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    X11TestListener owner_listener;
    owner->set_listener(&owner_listener);
    // the owner is shown, so the window manager has finished placing it before the press is aimed (§5.1)
    owner->show();
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(owner_native->state->connection)).data;
    const auto owner_origin = [owner_native, screen] {
        const xcb_translate_coordinates_cookie_t cookie = xcb_translate_coordinates(owner_native->state->connection, owner_native->state->window, screen->root, 0, 0);
        xcb_translate_coordinates_reply_t* reply = xcb_translate_coordinates_reply(owner_native->state->connection, cookie, nullptr);
        const Point origin{static_cast<float>(reply == nullptr ? 0 : reply->dst_x), static_cast<float>(reply == nullptr ? 0 : reply->dst_y)};
        std::free(reply);
        return origin;
    };
    const Point placed = owner_origin();
    const Rect anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const float inset = POPUP_CONTENT_INSET;
    WindowOptions popup_options;
    popup_options.title = "albor-x11-forward-popup";
    popup_options.size = Size{120.0f + inset * 2.0f, 80.0f + inset * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = inset;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = anchor;
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    X11TestListener listener;
    popup->set_listener(&listener);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    // a window manager may move a fresh toplevel, which no absolute press can predict, so that host skips (§5.1)
    if (!(owner_origin() == placed))
        GTEST_SKIP() << "a window manager moved the owner while the popup opened";
    // act a press lands in the margin over the trigger, which the trigger owns (§5.2)
    const float scale = popup->metrics().scale_factor;
    const auto pixels = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    const std::int16_t trigger_x = static_cast<std::int16_t>(placed.x + pixels(anchor.x + anchor.width * 0.5f));
    const std::int16_t trigger_y = static_cast<std::int16_t>(placed.y + pixels(anchor.y + anchor.height * 0.5f));
    xcb_get_geometry_cookie_t geometry_cookie = xcb_get_geometry(popup_native->state->connection, popup_native->state->window);
    xcb_get_geometry_reply_t* geometry = xcb_get_geometry_reply(popup_native->state->connection, geometry_cookie, nullptr);
    ASSERT_NE(geometry, nullptr);
    const std::int16_t local_x = static_cast<std::int16_t>(trigger_x - geometry->x);
    const std::int16_t local_y = static_cast<std::int16_t>(trigger_y - geometry->y);
    std::free(geometry);
    xcb_button_press_event_t press{};
    press.response_type = XCB_BUTTON_PRESS;
    press.event = popup_native->state->window;
    press.detail = 1;
    press.event_x = local_x;
    press.event_y = local_y;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert the owner received the press and the popup stayed open, which is the reference behaviour (§5.2)
    ASSERT_EQ(owner_listener.events.size(), 1U);
    EXPECT_EQ(owner_listener.events.front().kind, EventKind::PointerDown);
    // the press lands within one logical pixel of the trigger centre, because it was placed in device pixels (AD-27)
    EXPECT_NEAR(owner_listener.events.front().position.x, anchor.x + anchor.width * 0.5f, 1.0f);
    EXPECT_NEAR(owner_listener.events.front().position.y, anchor.y + anchor.height * 0.5f, 1.0f);
    EXPECT_TRUE(popup->visible());
    EXPECT_EQ(listener.closed, 0U);
    // act the release follows, which completes the gesture the owner began (§5.2)
    xcb_button_press_event_t release{};
    release.response_type = XCB_BUTTON_RELEASE;
    release.event = popup_native->state->window;
    release.detail = 1;
    release.event_x = local_x;
    release.event_y = local_y;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&release));
    // assert the owner saw the release, so no control of it is left pressed (§5.2)
    ASSERT_EQ(owner_listener.events.size(), 2U);
    EXPECT_EQ(owner_listener.events.back().kind, EventKind::PointerUp);
    // assert the release lands where the press landed, because one gesture is one point (§5.2, §8.3)
    EXPECT_NEAR(owner_listener.events.back().position.x, anchor.x + anchor.width * 0.5f, 1.0f);
    EXPECT_NEAR(owner_listener.events.back().position.y, anchor.y + anchor.height * 0.5f, 1.0f);
    // assert the popup never routed the forwarded gesture into its own tree (§5.2)
    EXPECT_TRUE(listener.events.empty());
    popup->close();
}

TEST(X11Platform, APressOnTheCardReachesThePopup) {
    // arrange a shown popup that reserved a margin, under a listener (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-card-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    WindowOptions popup_options;
    popup_options.title = "albor-x11-card-popup";
    popup_options.role = WindowRole::Popup;
    popup_options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    X11TestListener listener;
    popup->set_listener(&listener);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    // act a press lands on the card, which the margin leaves uncovered (§5.2)
    const float scale = popup->metrics().scale_factor;
    const auto pixel = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    xcb_button_press_event_t press{};
    press.response_type = XCB_BUTTON_PRESS;
    press.event = popup_native->state->window;
    press.detail = 1;
    press.event_x = pixel(POPUP_CONTENT_INSET + 5.0);
    press.event_y = pixel(POPUP_CONTENT_INSET + 5.0);
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert the popup kept the press, because its card is not the margin (§5.2)
    ASSERT_EQ(listener.events.size(), 1U);
    EXPECT_EQ(listener.events.front().kind, EventKind::PointerDown);
    EXPECT_TRUE(popup->visible());
    popup->close();
}

TEST(X11Platform, APressInTheMarginOfAPopupWithNoAnchorDismissesIt) {
    // arrange a popup anchored to no trigger, whose margin therefore belongs to nobody (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-no-anchor-popup";
    options.role = WindowRole::Popup;
    options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    options.content_inset = POPUP_CONTENT_INSET;
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(options);
    ASSERT_NE(popup, nullptr);
    X11TestListener listener;
    popup->set_listener(&listener);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    // act a press lands in the margin, which no trigger rectangle reclaims (§5.2)
    xcb_button_press_event_t press{};
    press.response_type = XCB_BUTTON_PRESS;
    press.event = popup_native->state->window;
    press.detail = 1;
    press.event_x = 2;
    press.event_y = 2;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert the popup dismissed itself and told the control once (§5.2)
    EXPECT_FALSE(popup->visible());
    EXPECT_EQ(listener.closed, 1U);
}

TEST(X11Platform, APressInTheMarginOverAWideTriggerReachesTheOwner) {
    // arrange a trigger that covers the whole owner, so any margin press lands on it (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-wide-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    X11TestListener owner_listener;
    owner->set_listener(&owner_listener);
    owner->show();
    WindowOptions popup_options;
    popup_options.title = "albor-x11-wide-popup";
    popup_options.role = WindowRole::Popup;
    popup_options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = owner->native_window_handle();
    // a trigger covering the whole owner makes the margin press a trigger press wherever it lands (§5.2)
    popup_options.anchor = Rect{.x = 0.0f, .y = 0.0f, .width = 240.0f, .height = 160.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    X11TestListener listener;
    popup->set_listener(&listener);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    // the manager may still be moving the owner, so the placement is re-run just before the press (§5.1)
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(owner_native->state->connection)).data;
    const auto owner_origin = [owner_native, screen] {
        const xcb_translate_coordinates_cookie_t cookie = xcb_translate_coordinates(owner_native->state->connection, owner_native->state->window, screen->root, 0, 0);
        xcb_translate_coordinates_reply_t* reply = xcb_translate_coordinates_reply(owner_native->state->connection, cookie, nullptr);
        const Point origin{static_cast<float>(reply == nullptr ? 0 : reply->dst_x), static_cast<float>(reply == nullptr ? 0 : reply->dst_y)};
        std::free(reply);
        return origin;
    };
    Point placed = owner_origin();
    int stable = 0;
    for (int attempt = 0; attempt < 100 && stable < 5; attempt++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const Point settled = owner_origin();
        stable = settled == placed ? stable + 1 : 0;
        placed = settled;
    }
    popup->set_content_inset(POPUP_CONTENT_INSET);
    // act a press lands in the top margin, which the wide trigger reclaims (§5.2)
    const float scale = popup->metrics().scale_factor;
    const auto pixel = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    xcb_button_press_event_t press{};
    press.response_type = XCB_BUTTON_PRESS;
    press.event = popup_native->state->window;
    press.detail = 1;
    press.event_x = pixel(POPUP_CONTENT_INSET + 60.0);
    press.event_y = 2;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert the owner received the press and the popup stayed open (§5.2)
    ASSERT_EQ(owner_listener.events.size(), 1U);
    EXPECT_EQ(owner_listener.events.front().kind, EventKind::PointerDown);
    EXPECT_TRUE(popup->visible());
    EXPECT_EQ(listener.closed, 0U);
    // act the release follows the press, which completes the gesture (§5.2)
    press.response_type = XCB_BUTTON_RELEASE;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert the owner saw the release, so the gesture is closed on its side too (§5.2)
    ASSERT_EQ(owner_listener.events.size(), 2U);
    EXPECT_EQ(owner_listener.events.back().kind, EventKind::PointerUp);
    // assert the popup never routed the pair into its own tree (§5.2)
    EXPECT_TRUE(listener.events.empty());
    popup->close();
}

TEST(X11Platform, AWheelInTheMarginDismissesInsteadOfToggling) {
    // arrange a shown popup whose trigger covers the owner, so the margin press would otherwise be forwarded (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-wheel-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    X11TestListener owner_listener;
    owner->set_listener(&owner_listener);
    owner->show();
    WindowOptions popup_options;
    popup_options.title = "albor-x11-wheel-popup";
    popup_options.role = WindowRole::Popup;
    popup_options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 0.0f, .y = 0.0f, .width = 240.0f, .height = 160.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    X11TestListener listener;
    popup->set_listener(&listener);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    // act one wheel notch lands in the margin, which no trigger may swallow (§5.2)
    const float scale = popup->metrics().scale_factor;
    const auto pixel = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    xcb_button_press_event_t wheel{};
    wheel.response_type = XCB_BUTTON_PRESS;
    wheel.event = popup_native->state->window;
    wheel.detail = 4;
    wheel.event_x = pixel(POPUP_CONTENT_INSET + 60.0);
    wheel.event_y = 2;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&wheel));
    // assert the popup dismissed instead of forwarding a scroll to the trigger (§5.2)
    EXPECT_FALSE(popup->visible());
    EXPECT_EQ(listener.closed, 1U);
    EXPECT_TRUE(owner_listener.events.empty());
}

TEST(X11Platform, APopupWithoutAMarginSplitsItsPressOnTheWindowEdge) {
    // arrange two popups that reserve no margin, which the cheap press test serves (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-flat-popup";
    options.role = WindowRole::Popup;
    options.size = Size{120.0f, 80.0f};
    const std::unique_ptr<PlatformWindow> inside = PlatformWindow::create(options);
    ASSERT_NE(inside, nullptr);
    X11TestListener inside_listener;
    inside->set_listener(&inside_listener);
    const auto* inside_native = static_cast<const x11::X11NativeSurface*>(inside->native_handle().object());
    ASSERT_NE(inside_native, nullptr);
    inside->show();
    ASSERT_TRUE(inside->visible());
    // act a press lands inside the surface, which is its own content (§5.2)
    xcb_button_press_event_t press{};
    press.response_type = XCB_BUTTON_PRESS;
    press.event = inside_native->state->window;
    press.detail = 1;
    press.event_x = 2;
    press.event_y = 2;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // act a press the server reports beyond the window corner is outside it without a query (§5.1)
    xcb_button_press_event_t beyond{};
    beyond.response_type = XCB_BUTTON_PRESS;
    beyond.event = inside_native->state->window;
    beyond.detail = 1;
    beyond.event_x = -5;
    beyond.event_y = -5;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&beyond));
    // assert the popup kept the press, because a window without a margin is all card (§5.2)
    ASSERT_EQ(inside_listener.events.size(), 1U);
    EXPECT_EQ(inside_listener.events.front().kind, EventKind::PointerDown);
    // assert the out of window press dismissed it, which the cheap test answers without a round trip (§5.1)
    EXPECT_FALSE(inside->visible());
    EXPECT_EQ(inside_listener.closed, 1U);
    inside->close();
    // arrange a second popup of the same shape, which the edge press dismisses (§5.2)
    const std::unique_ptr<PlatformWindow> outside = PlatformWindow::create(options);
    ASSERT_NE(outside, nullptr);
    X11TestListener outside_listener;
    outside->set_listener(&outside_listener);
    const auto* outside_native = static_cast<const x11::X11NativeSurface*>(outside->native_handle().object());
    ASSERT_NE(outside_native, nullptr);
    outside->show();
    // act a press lands on the window edge, which the server reports for a grabbed press outside it (§5.1)
    press.event = outside_native->state->window;
    press.event_x = static_cast<std::int16_t>(outside->metrics().pixel_size.width);
    press.event_y = static_cast<std::int16_t>(outside->metrics().pixel_size.height);
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert the edge press dismissed the popup and told the control once (§5.2)
    EXPECT_FALSE(outside->visible());
    EXPECT_EQ(outside_listener.closed, 1U);
}

TEST(X11Platform, AReleasedMarginPlacesTheCardOnTheAnchor) {
    // arrange a shown popup whose surface refused the alpha of its margin (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-release-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    // the owner is shown, so the window manager has finished placing it before the popup is placed (§5.1)
    owner->show();
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(owner_native->state->connection)).data;
    const auto owner_origin = [owner_native, screen] {
        const xcb_translate_coordinates_cookie_t cookie = xcb_translate_coordinates(owner_native->state->connection, owner_native->state->window, screen->root, 0, 0);
        xcb_translate_coordinates_reply_t* reply = xcb_translate_coordinates_reply(owner_native->state->connection, cookie, nullptr);
        const Point origin{static_cast<float>(reply == nullptr ? 0 : reply->dst_x), static_cast<float>(reply == nullptr ? 0 : reply->dst_y)};
        std::free(reply);
        return origin;
    };
    // the manager reparents a fresh toplevel asynchronously, so its origin is read until it holds still (§5.1)
    Point placed = owner_origin();
    int stable = 0;
    for (int attempt = 0; attempt < 100 && stable < 5; attempt++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const Point settled = owner_origin();
        stable = settled == placed ? stable + 1 : 0;
        placed = settled;
    }
    const float inset = POPUP_CONTENT_INSET;
    WindowOptions popup_options;
    popup_options.title = "albor-x11-release-popup";
    popup_options.size = Size{120.0f + inset * 2.0f, 80.0f + inset * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = inset;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    // a window manager may move a fresh toplevel, which no absolute placement can predict, so that host skips (§5.1)
    if (!(owner_origin() == placed))
        GTEST_SKIP() << "a window manager moved the owner while the popup opened";
    // act the margin is released, which an opaque surface reports (§5.2)
    popup->set_content_inset(0.0f);
    xcb_get_geometry_cookie_t geometry_cookie = xcb_get_geometry(popup_native->state->connection, popup_native->state->window);
    xcb_get_geometry_reply_t* geometry = xcb_get_geometry_reply(popup_native->state->connection, geometry_cookie, nullptr);
    ASSERT_NE(geometry, nullptr);
    // the placement is expressed in device pixels, which the resolved scale turns the anchor into (AD-27)
    const float scale = popup->metrics().scale_factor;
    const auto pixels = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    // assert the card now hangs on the anchor, because the surface reserves nothing (§5.2)
    EXPECT_EQ(geometry->x, static_cast<std::int16_t>(std::max<std::int16_t>(0, static_cast<std::int16_t>(static_cast<std::int16_t>(placed.x) + pixels(10.0)))));
    EXPECT_EQ(geometry->y, static_cast<std::int16_t>(static_cast<std::int16_t>(placed.y) + pixels(20.0) + pixels(24.0)));
    std::free(geometry);
    popup->close();
}

TEST(X11Platform, AMarginThatIsNoNumberPlacesTheCardOnTheAnchor) {
    // arrange a shown popup that reserved a cast margin (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-nan-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    owner->show();
    const auto* owner_native = static_cast<const x11::X11NativeSurface*>(owner->native_handle().object());
    ASSERT_NE(owner_native, nullptr);
    xcb_screen_t* screen = xcb_setup_roots_iterator(xcb_get_setup(owner_native->state->connection)).data;
    const auto owner_origin = [owner_native, screen] {
        const xcb_translate_coordinates_cookie_t cookie = xcb_translate_coordinates(owner_native->state->connection, owner_native->state->window, screen->root, 0, 0);
        xcb_translate_coordinates_reply_t* reply = xcb_translate_coordinates_reply(owner_native->state->connection, cookie, nullptr);
        const Point origin{static_cast<float>(reply == nullptr ? 0 : reply->dst_x), static_cast<float>(reply == nullptr ? 0 : reply->dst_y)};
        std::free(reply);
        return origin;
    };
    Point placed = owner_origin();
    int stable = 0;
    for (int attempt = 0; attempt < 100 && stable < 5; attempt++) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const Point settled = owner_origin();
        stable = settled == placed ? stable + 1 : 0;
        placed = settled;
    }
    WindowOptions popup_options;
    popup_options.title = "albor-x11-nan-popup";
    popup_options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    if (!(owner_origin() == placed))
        GTEST_SKIP() << "a window manager moved the owner while the popup opened";
    // act the margin is replaced by a value that is not a number, which reserves nothing (§5.2)
    popup->set_content_inset(std::numeric_limits<float>::quiet_NaN());
    xcb_get_geometry_cookie_t geometry_cookie = xcb_get_geometry(popup_native->state->connection, popup_native->state->window);
    xcb_get_geometry_reply_t* geometry = xcb_get_geometry_reply(popup_native->state->connection, geometry_cookie, nullptr);
    ASSERT_NE(geometry, nullptr);
    // assert the card hangs on the anchor, because no margin was left to shift it (§5.2)
    const float scale = popup->metrics().scale_factor;
    const auto pixel = [scale](double logical) { return static_cast<std::int16_t>(std::lround(logical * static_cast<double>(scale))); };
    EXPECT_EQ(geometry->x, static_cast<std::int16_t>(std::max<std::int16_t>(0, static_cast<std::int16_t>(static_cast<std::int16_t>(placed.x) + pixel(10.0)))));
    EXPECT_EQ(geometry->y, static_cast<std::int16_t>(static_cast<std::int16_t>(placed.y) + pixel(20.0) + pixel(24.0)));
    std::free(geometry);
    popup->close();
}

TEST(X11Platform, APressInTheCastMarginOffTheTriggerDismissesThePopup) {
    // arrange a shown popup whose margin the press reaches away from the trigger (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-x11-margin-owner";
    owner_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    WindowOptions popup_options;
    popup_options.title = "albor-x11-margin-popup";
    popup_options.role = WindowRole::Popup;
    popup_options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    X11TestListener listener;
    popup->set_listener(&listener);
    const auto* popup_native = static_cast<const x11::X11NativeSurface*>(popup->native_handle().object());
    ASSERT_NE(popup_native, nullptr);
    popup->show();
    // act a press lands in the margin above and left of the card, which is no control at all (§5.2)
    xcb_button_press_event_t press{};
    press.response_type = XCB_BUTTON_PRESS;
    press.event = popup_native->state->window;
    press.detail = 1;
    press.event_x = 2;
    press.event_y = 2;
    x11::dispatch_x11_event(reinterpret_cast<xcb_generic_event_t*>(&press));
    // assert the popup left the screen and the framework was told, so the control closes (§5.2)
    EXPECT_FALSE(popup->visible());
    EXPECT_EQ(listener.closed, 1U);
}

TEST(X11Platform, SelectsTheAdapterFromTheEnvironment) {
    // arrange the x11 environment, which the loader names when no wayland session is present (§5.3, AD-22)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-selection";
    options.size = Size{120.0f, 80.0f};
    // act the installed factory builds the window
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert the x11 adapter is the one the environment selected, which carries no marker of its own (§5.3)
    ASSERT_NE(window, nullptr);
    EXPECT_NE(dynamic_cast<x11::X11PlatformWindow*>(window.get()), nullptr);
}

TEST(X11Platform, AWindowWithAMalformedIconWritesNoProperty) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // a direct resource whose buffer is shorter than its extent, which the set must drop (§6.4)
    const std::shared_ptr<const ImageResource> malformed = std::make_shared<const ImageResource>(1, 2, 2, ImageFormat::RGBA8, std::vector<std::uint8_t>(4, 0));
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{malformed});
    WindowOptions options;
    options.title = "albor-x11-malformed-icon";
    options.size = Size{120.0f, 80.0f};
    options.icon = icons;
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    // the icon is absent, because the only size carried no valid pixels (§5.1)
    const std::uint16_t icon_length = static_cast<std::uint16_t>(std::strlen("_NET_WM_ICON"));
    const xcb_intern_atom_cookie_t icon_atom_cookie = xcb_intern_atom(connection, 0, icon_length, "_NET_WM_ICON");
    xcb_intern_atom_reply_t* icon_atom = xcb_intern_atom_reply(connection, icon_atom_cookie, nullptr);
    ASSERT_NE(icon_atom, nullptr);
    const xcb_get_property_cookie_t icon_cookie = xcb_get_property(connection, 0, native->state->window, icon_atom->atom, XCB_ATOM_CARDINAL, 0, 1024);
    xcb_get_property_reply_t* icon_reply = xcb_get_property_reply(connection, icon_cookie, nullptr);
    ASSERT_NE(icon_reply, nullptr);
    EXPECT_EQ(icon_reply->type, XCB_ATOM_NONE);
    std::free(icon_atom);
    std::free(icon_reply);
}

TEST(X11Platform, AFixedDialogPinsItsExtentAndDropsFrameActions) {
    // arrange a display, which the x11 runner provides and a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = false;
    options.title = "albor-x11-fixed-dialog";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    const std::uint32_t width = static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.width));
    const std::uint32_t height = static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.height));
    // the fixed extent is the icccm size hints property
    const xcb_intern_atom_cookie_t hints_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("WM_NORMAL_HINTS")), "WM_NORMAL_HINTS");
    xcb_intern_atom_reply_t* hints_atom = xcb_intern_atom_reply(connection, hints_atom_cookie, nullptr);
    ASSERT_NE(hints_atom, nullptr);
    const xcb_get_property_cookie_t hints_cookie = xcb_get_property(connection, 0, native->state->window, hints_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 18);
    std::free(hints_atom);
    xcb_get_property_reply_t* hints = xcb_get_property_reply(connection, hints_cookie, nullptr);
    ASSERT_NE(hints, nullptr);
    ASSERT_EQ(hints->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(hints), 18 * 4);
    const auto* hint_values = static_cast<const std::uint32_t*>(xcb_get_property_value(hints));
    constexpr std::uint32_t PMIN_SIZE = 1u << 4;
    constexpr std::uint32_t PMAX_SIZE = 1u << 5;
    constexpr std::uint32_t PBASE_SIZE = 1u << 8;
    EXPECT_NE(hint_values[0] & PMIN_SIZE, 0u);
    EXPECT_NE(hint_values[0] & PMAX_SIZE, 0u);
    EXPECT_NE(hint_values[0] & PBASE_SIZE, 0u);
    EXPECT_EQ(hint_values[5], width);
    EXPECT_EQ(hint_values[6], height);
    EXPECT_EQ(hint_values[7], width);
    EXPECT_EQ(hint_values[8], height);
    EXPECT_EQ(hint_values[15], width);
    EXPECT_EQ(hint_values[16], height);
    std::free(hints);
    // the motif functions drop resize, minimize and maximize, while move and close stay
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    std::free(motif_atom);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_HINTS_FUNCTIONS = 1u << 0;
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[0] & MWM_HINTS_FUNCTIONS, 0u);
    EXPECT_EQ(motif_values[1] & (MWM_FUNC_RESIZE | MWM_FUNC_MINIMIZE | MWM_FUNC_MAXIMIZE), 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_CLOSE, 0u);
    std::free(motif);
    // the window names the dialog type, which the manager draws dialog chrome for
    const xcb_intern_atom_cookie_t type_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_NET_WM_WINDOW_TYPE")), "_NET_WM_WINDOW_TYPE");
    xcb_intern_atom_reply_t* type_atom = xcb_intern_atom_reply(connection, type_atom_cookie, nullptr);
    ASSERT_NE(type_atom, nullptr);
    const xcb_intern_atom_cookie_t dialog_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_NET_WM_WINDOW_TYPE_DIALOG")), "_NET_WM_WINDOW_TYPE_DIALOG");
    xcb_intern_atom_reply_t* dialog_atom = xcb_intern_atom_reply(connection, dialog_atom_cookie, nullptr);
    ASSERT_NE(dialog_atom, nullptr);
    const xcb_get_property_cookie_t type_cookie = xcb_get_property(connection, 0, native->state->window, type_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 1);
    xcb_get_property_reply_t* type = xcb_get_property_reply(connection, type_cookie, nullptr);
    ASSERT_NE(type, nullptr);
    ASSERT_EQ(type->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(type), 4);
    const auto* type_values = static_cast<const xcb_atom_t*>(xcb_get_property_value(type));
    EXPECT_EQ(type_values[0], dialog_atom->atom);
    std::free(type_atom);
    std::free(dialog_atom);
    std::free(type);
    window->close();
}

TEST(X11Platform, AResizableDialogNamesTheDialogTypeWithoutFixedHints) {
    // arrange a resizable dialog, whose chrome the window manager keeps (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = true;
    options.title = "albor-x11-resizable-dialog";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    // the size hints are absent, because a resizable frame leaves the extent free
    const xcb_intern_atom_cookie_t hints_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("WM_NORMAL_HINTS")), "WM_NORMAL_HINTS");
    xcb_intern_atom_reply_t* hints_atom = xcb_intern_atom_reply(connection, hints_atom_cookie, nullptr);
    ASSERT_NE(hints_atom, nullptr);
    const xcb_get_property_cookie_t hints_cookie = xcb_get_property(connection, 0, native->state->window, hints_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 18);
    xcb_get_property_reply_t* hints = xcb_get_property_reply(connection, hints_cookie, nullptr);
    ASSERT_NE(hints, nullptr);
    EXPECT_EQ(hints->type, XCB_ATOM_NONE);
    std::free(hints_atom);
    std::free(hints);
    // the motif functions keep resize, move and close, while the dialog default leaves minimize and maximize off
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[1] & MWM_FUNC_RESIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_EQ(motif_values[1] & (MWM_FUNC_MINIMIZE | MWM_FUNC_MAXIMIZE), 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_CLOSE, 0u);
    std::free(motif_atom);
    std::free(motif);
    // the dialog type is present, because the role is the dialog role
    const xcb_intern_atom_cookie_t type_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_NET_WM_WINDOW_TYPE")), "_NET_WM_WINDOW_TYPE");
    xcb_intern_atom_reply_t* type_atom = xcb_intern_atom_reply(connection, type_atom_cookie, nullptr);
    ASSERT_NE(type_atom, nullptr);
    const xcb_intern_atom_cookie_t dialog_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_NET_WM_WINDOW_TYPE_DIALOG")), "_NET_WM_WINDOW_TYPE_DIALOG");
    xcb_intern_atom_reply_t* dialog_atom = xcb_intern_atom_reply(connection, dialog_atom_cookie, nullptr);
    ASSERT_NE(dialog_atom, nullptr);
    const xcb_get_property_cookie_t type_cookie = xcb_get_property(connection, 0, native->state->window, type_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 1);
    xcb_get_property_reply_t* type = xcb_get_property_reply(connection, type_cookie, nullptr);
    ASSERT_NE(type, nullptr);
    ASSERT_EQ(type->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(type), 4);
    const auto* type_values = static_cast<const xcb_atom_t*>(xcb_get_property_value(type));
    EXPECT_EQ(type_values[0], dialog_atom->atom);
    std::free(type_atom);
    std::free(dialog_atom);
    std::free(type);
    window->close();
}

TEST(X11Platform, ADefaultNormalWindowRequestsEveryFrameAction) {
    // arrange a default normal window, whose role carries the standard frame (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.title = "albor-x11-normal";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    // the size hints are absent, because a resizable frame leaves the extent free
    const xcb_intern_atom_cookie_t hints_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("WM_NORMAL_HINTS")), "WM_NORMAL_HINTS");
    xcb_intern_atom_reply_t* hints_atom = xcb_intern_atom_reply(connection, hints_atom_cookie, nullptr);
    ASSERT_NE(hints_atom, nullptr);
    const xcb_get_property_cookie_t hints_cookie = xcb_get_property(connection, 0, native->state->window, hints_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 18);
    xcb_get_property_reply_t* hints = xcb_get_property_reply(connection, hints_cookie, nullptr);
    ASSERT_NE(hints, nullptr);
    EXPECT_EQ(hints->type, XCB_ATOM_NONE);
    std::free(hints_atom);
    std::free(hints);
    // the motif functions name resize, move, minimize, maximize and close
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_HINTS_FUNCTIONS = 1u << 0;
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[0] & MWM_HINTS_FUNCTIONS, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_RESIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MINIMIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MAXIMIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_CLOSE, 0u);
    std::free(motif_atom);
    std::free(motif);
    window->close();
}

TEST(X11Platform, ANormalWindowDropsTheActionsItsChromeRemoves) {
    // arrange a normal window that keeps resize but drops minimize, maximize and close (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.minimizable = false;
    options.maximizable = false;
    options.closable = false;
    options.title = "albor-x11-reduced-normal";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[1] & MWM_FUNC_RESIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_EQ(motif_values[1] & (MWM_FUNC_MINIMIZE | MWM_FUNC_MAXIMIZE | MWM_FUNC_CLOSE), 0u);
    std::free(motif_atom);
    std::free(motif);
    window->close();
}

TEST(X11Platform, ANormalWindowCanDropOnlyMinimize) {
    // arrange a normal window that keeps every frame action except minimize (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.minimizable = false;
    options.title = "albor-x11-no-minimize";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[1] & MWM_FUNC_RESIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_EQ(motif_values[1] & MWM_FUNC_MINIMIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MAXIMIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_CLOSE, 0u);
    std::free(motif_atom);
    std::free(motif);
    window->close();
}

TEST(X11Platform, ANormalWindowCanDropOnlyMaximize) {
    // arrange a normal window that keeps every frame action except maximize (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.maximizable = false;
    options.title = "albor-x11-no-maximize";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[1] & MWM_FUNC_RESIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MINIMIZE, 0u);
    EXPECT_EQ(motif_values[1] & MWM_FUNC_MAXIMIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_CLOSE, 0u);
    std::free(motif_atom);
    std::free(motif);
    window->close();
}

TEST(X11Platform, AFixedNormalWindowResolvesMinimizeAndMaximizeOff) {
    // arrange a fixed normal window, whose dependent flags resolve off (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.resizable = false;
    options.title = "albor-x11-fixed-normal";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    // the size hints pin the extent, which a fixed frame carries
    const xcb_intern_atom_cookie_t hints_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("WM_NORMAL_HINTS")), "WM_NORMAL_HINTS");
    xcb_intern_atom_reply_t* hints_atom = xcb_intern_atom_reply(connection, hints_atom_cookie, nullptr);
    ASSERT_NE(hints_atom, nullptr);
    const xcb_get_property_cookie_t hints_cookie = xcb_get_property(connection, 0, native->state->window, hints_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 18);
    xcb_get_property_reply_t* hints = xcb_get_property_reply(connection, hints_cookie, nullptr);
    ASSERT_NE(hints, nullptr);
    EXPECT_NE(hints->type, XCB_ATOM_NONE);
    std::free(hints_atom);
    std::free(hints);
    // the motif functions keep move and close, while resize, minimize and maximize are absent
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_CLOSE, 0u);
    EXPECT_EQ(motif_values[1] & (MWM_FUNC_RESIZE | MWM_FUNC_MINIMIZE | MWM_FUNC_MAXIMIZE), 0u);
    std::free(motif_atom);
    std::free(motif);
    window->close();
}

TEST(X11Platform, AFixedNormalWindowKeepsAnExplicitMinimize) {
    // arrange a fixed normal window that explicitly asks for minimize (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.resizable = false;
    options.minimizable = true;
    options.title = "albor-x11-fixed-minimizable";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    const xcb_intern_atom_cookie_t motif_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_MOTIF_WM_HINTS")), "_MOTIF_WM_HINTS");
    xcb_intern_atom_reply_t* motif_atom = xcb_intern_atom_reply(connection, motif_atom_cookie, nullptr);
    ASSERT_NE(motif_atom, nullptr);
    const xcb_get_property_cookie_t motif_cookie = xcb_get_property(connection, 0, native->state->window, motif_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 5);
    xcb_get_property_reply_t* motif = xcb_get_property_reply(connection, motif_cookie, nullptr);
    ASSERT_NE(motif, nullptr);
    ASSERT_EQ(motif->format, 32);
    ASSERT_EQ(xcb_get_property_value_length(motif), 5 * 4);
    const auto* motif_values = static_cast<const std::uint32_t*>(xcb_get_property_value(motif));
    constexpr std::uint32_t MWM_FUNC_RESIZE = 1u << 1;
    constexpr std::uint32_t MWM_FUNC_MOVE = 1u << 2;
    constexpr std::uint32_t MWM_FUNC_MINIMIZE = 1u << 3;
    constexpr std::uint32_t MWM_FUNC_MAXIMIZE = 1u << 4;
    constexpr std::uint32_t MWM_FUNC_CLOSE = 1u << 5;
    EXPECT_NE(motif_values[1] & MWM_FUNC_MOVE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_MINIMIZE, 0u);
    EXPECT_NE(motif_values[1] & MWM_FUNC_CLOSE, 0u);
    EXPECT_EQ(motif_values[1] & (MWM_FUNC_RESIZE | MWM_FUNC_MAXIMIZE), 0u);
    std::free(motif_atom);
    std::free(motif);
    window->close();
}

TEST(X11Platform, AProgrammaticResizeUpdatesTheFixedExtentHints) {
    // arrange a fixed normal window, which keeps its size hints after a programmatic resize (§5.1)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions options;
    options.resizable = false;
    options.title = "albor-x11-fixed-normal";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const auto* native = static_cast<const x11::X11NativeSurface*>(window->native_handle().object());
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    xcb_connection_t* connection = native->state->connection;
    const xcb_intern_atom_cookie_t hints_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("WM_NORMAL_HINTS")), "WM_NORMAL_HINTS");
    xcb_intern_atom_reply_t* hints_atom = xcb_intern_atom_reply(connection, hints_atom_cookie, nullptr);
    ASSERT_NE(hints_atom, nullptr);
    const xcb_get_property_cookie_t before_cookie = xcb_get_property(connection, 0, native->state->window, hints_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 18);
    xcb_get_property_reply_t* before = xcb_get_property_reply(connection, before_cookie, nullptr);
    ASSERT_NE(before, nullptr);
    ASSERT_EQ(xcb_get_property_value_length(before), 18 * 4);
    const auto* before_values = static_cast<const std::uint32_t*>(xcb_get_property_value(before));
    EXPECT_EQ(before_values[5], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.width)));
    EXPECT_EQ(before_values[6], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.height)));
    std::free(before);
    // act
    window->set_size(Size{300.0f, 180.0f});
    // assert
    const xcb_get_property_cookie_t after_cookie = xcb_get_property(connection, 0, native->state->window, hints_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 18);
    xcb_get_property_reply_t* after = xcb_get_property_reply(connection, after_cookie, nullptr);
    ASSERT_NE(after, nullptr);
    ASSERT_EQ(xcb_get_property_value_length(after), 18 * 4);
    const auto* after_values = static_cast<const std::uint32_t*>(xcb_get_property_value(after));
    EXPECT_EQ(after_values[5], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.width)));
    EXPECT_EQ(after_values[6], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.height)));
    EXPECT_EQ(after_values[7], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.width)));
    EXPECT_EQ(after_values[8], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.height)));
    EXPECT_EQ(after_values[15], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.width)));
    EXPECT_EQ(after_values[16], static_cast<std::uint32_t>(std::round(window->metrics().pixel_size.height)));
    std::free(after);
    // the normal role names no dialog type
    const xcb_intern_atom_cookie_t type_atom_cookie = xcb_intern_atom(connection, 0, static_cast<std::uint16_t>(std::strlen("_NET_WM_WINDOW_TYPE")), "_NET_WM_WINDOW_TYPE");
    xcb_intern_atom_reply_t* type_atom = xcb_intern_atom_reply(connection, type_atom_cookie, nullptr);
    ASSERT_NE(type_atom, nullptr);
    const xcb_get_property_cookie_t type_cookie = xcb_get_property(connection, 0, native->state->window, type_atom->atom, XCB_GET_PROPERTY_TYPE_ANY, 0, 1);
    xcb_get_property_reply_t* type = xcb_get_property_reply(connection, type_cookie, nullptr);
    ASSERT_NE(type, nullptr);
    EXPECT_EQ(type->type, XCB_ATOM_NONE);
    std::free(hints_atom);
    std::free(type_atom);
    std::free(type);
    window->close();
}

TEST(X11Clipboard, InstallsTheClipboard) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // act the platform auto install builds the selection surface (§3.5)
    Clipboard* clipboard = process_clipboard();
    // assert the clipboard is reachable and starts empty (§3.5)
    ASSERT_NE(clipboard, nullptr);
    EXPECT_TRUE(clipboard->ready());
    clipboard->set_text("");
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(X11Clipboard, IgnoresEventsAddressedElsewhere) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the process clipboard, which owns the hidden selection window (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // act a null event names no selection fact
    EXPECT_FALSE(x11::dispatch_clipboard_event(nullptr));
    // act a selection request for another owner is not ours to serve
    xcb_selection_request_event_t request{};
    request.response_type = XCB_SELECTION_REQUEST;
    request.owner = XCB_NONE;
    EXPECT_FALSE(x11::dispatch_clipboard_event(reinterpret_cast<xcb_generic_event_t*>(&request)));
    // act a selection clear for another owner is not ours to record
    xcb_selection_clear_event_t clear{};
    clear.response_type = XCB_SELECTION_CLEAR;
    clear.owner = XCB_NONE;
    EXPECT_FALSE(x11::dispatch_clipboard_event(reinterpret_cast<xcb_generic_event_t*>(&clear)));
    // act a selection notify for another requestor is not ours to read
    xcb_selection_notify_event_t notify{};
    notify.response_type = XCB_SELECTION_NOTIFY;
    notify.requestor = XCB_NONE;
    EXPECT_FALSE(x11::dispatch_clipboard_event(reinterpret_cast<xcb_generic_event_t*>(&notify)));
    // act a property event for another window is not ours to record
    xcb_property_notify_event_t property{};
    property.response_type = XCB_PROPERTY_NOTIFY;
    property.window = XCB_NONE;
    EXPECT_FALSE(x11::dispatch_clipboard_event(reinterpret_cast<xcb_generic_event_t*>(&property)));
}

TEST(X11Clipboard, ServesOnlyItsOwnSelection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange an own copy, whose hidden window owns CLIPBOARD (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("owned");
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionRequestor requestor;
    ASSERT_TRUE(requestor.ready());
    const xcb_get_selection_owner_cookie_t owner_cookie = xcb_get_selection_owner(connection->connection(), requestor.atoms().clipboard);
    xcb_get_selection_owner_reply_t* owner_reply = xcb_get_selection_owner_reply(connection->connection(), owner_cookie, nullptr);
    ASSERT_NE(owner_reply, nullptr);
    const xcb_window_t hidden = owner_reply->owner;
    ASSERT_NE(hidden, XCB_NONE);
    std::free(owner_reply);
    // act a selection notify outside a transfer is not ours to read
    xcb_selection_notify_event_t notify{};
    notify.response_type = XCB_SELECTION_NOTIFY;
    notify.requestor = hidden;
    notify.selection = requestor.atoms().clipboard;
    notify.target = requestor.atoms().utf8;
    notify.property = XCB_NONE;
    EXPECT_TRUE(x11::dispatch_clipboard_event(reinterpret_cast<xcb_generic_event_t*>(&notify)));
    // act a request for another selection is not ours to serve
    xcb_selection_request_event_t request{};
    request.response_type = XCB_SELECTION_REQUEST;
    request.owner = hidden;
    request.requestor = requestor.window();
    request.selection = XCB_ATOM_PRIMARY;
    request.target = requestor.atoms().utf8;
    request.property = requestor.atoms().property;
    EXPECT_TRUE(x11::dispatch_clipboard_event(reinterpret_cast<xcb_generic_event_t*>(&request)));
    clipboard->set_text("");
}

TEST(X11Clipboard, OwnCopyRoundTrips) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the process clipboard, which the platform auto install built (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act the clipboard copies its own text, which a paste must read back
    clipboard->set_text("own \xC3\xA9\nsecond line");
    // assert the own record answers without a requestor round trip (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "own \xC3\xA9\nsecond line");
    // act the clipboard copies nothing, which releases the selection
    clipboard->set_text("");
    // assert the released selection reports no text (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(X11Clipboard, AnEmptyCopyClearsAForeignSelection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange a foreign owner, which the process clipboard reads (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    TestSelectionOwner owner("foreign", {"UTF8_STRING"});
    ASSERT_TRUE(owner.ready());
    ASSERT_TRUE(clipboard->has_text());
    ASSERT_EQ(clipboard->text(), "foreign");
    // act an empty copy disowns the selection, which no owner survives (§3.5)
    clipboard->set_text("");
    // assert the disowned selection carries nothing, which a paste reports (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(X11Clipboard, AStaleReleaseDoesNotEraseALaterCopy) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange a copy, its release and a later copy, which leaves the release's clear queued (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("first");
    clipboard->set_text("");
    clipboard->set_text("second");
    // arrange the app connection is pumped, which dispatches the queued clear (§3.5)
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    for (int attempt = 0; attempt < 10; attempt++) {
        while (xcb_generic_event_t* event = xcb_poll_for_event(connection->connection())) {
            x11::dispatch_x11_event(event);
            std::free(event);
        }
        xcb_flush(connection->connection());
        pollfd display = {connection->fd(), POLLIN, 0};
        (void)poll(&display, 1, 10);
    }
    // assert the later copy survives, which the server's owner protects (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "second");
    clipboard->set_text("");
}

TEST(X11Clipboard, ReadsAForeignUtf8Selection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the process clipboard and a second connection that owns CLIPBOARD (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    const std::string expected = "Albor \xC3\xA9\nsecond line";
    TestSelectionOwner owner(expected, {"UTF8_STRING"});
    ASSERT_TRUE(owner.ready());
    // assert the text survives exactly, which utf8 preserves (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), expected);
}

TEST(X11Clipboard, ReadsAForeignLatin1Selection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the process clipboard and a latin1 owner, which offers only STRING (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    TestSelectionOwner owner("caf\xE9", {"STRING"});
    ASSERT_TRUE(owner.ready());
    // assert the latin1 byte became its utf8 character, which no mojibake follows (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "caf\xC3\xA9");
}

TEST(X11Clipboard, ReadsAForeignLegacyTextSelection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the process clipboard and an owner that offers only the legacy TEXT target (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    TestSelectionOwner owner("caf\xE9", {"TEXT"});
    ASSERT_TRUE(owner.ready());
    // assert the last fallback reached TEXT, which no mojibake follows (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "caf\xC3\xA9");
}

TEST(X11Clipboard, ReadsAForeignIncrementalSelection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange a payload above the slice budget, which the transfer deadline must outlast (§3.5)
    std::string large(2 * 1024 * 1024, 'a');
    large += "\xC3\xA9";
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    TestSelectionOwner owner(large, {"UTF8_STRING"});
    ASSERT_TRUE(owner.ready());
    // assert every chunk arrived in order, which no truncation survives (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), large);
}

TEST(X11Clipboard, RefusesASelectionWithNoText) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange an owner that advertises only a non-text flavour (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    TestSelectionOwner owner("opaque", {"image/png"});
    ASSERT_TRUE(owner.ready());
    // assert the target probe reports none, which a paste reads as nothing (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(X11Clipboard, ARequestorRefusalReturnsNothing) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange an owner that lists text but refuses every data request (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    TestSelectionOwner owner("refused", {"UTF8_STRING"}, true);
    ASSERT_TRUE(owner.ready());
    // assert the refusal leaves no text, which the empty answer reports (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(X11Clipboard, OwnershipLossClearsTheText) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange an own copy, which a second owner replaces (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("own text");
    ASSERT_TRUE(clipboard->has_text());
    ASSERT_EQ(clipboard->text(), "own text");
    // arrange the second owner takes the selection, which sends the clear to ours (§3.5)
    TestSelectionOwner owner("foreign", {"UTF8_STRING"});
    ASSERT_TRUE(owner.ready());
    // arrange the app connection is pumped until the clear is dispatched (§3.5)
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    for (int attempt = 0; attempt < 100; attempt++) {
        while (xcb_generic_event_t* event = xcb_poll_for_event(connection->connection())) {
            x11::dispatch_x11_event(event);
            std::free(event);
        }
        xcb_flush(connection->connection());
        pollfd display = {connection->fd(), POLLIN, 0};
        (void)poll(&display, 1, 10);
    }
    // assert the own text did not survive the loss, which the foreign selection replaces (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "foreign");
}

TEST(X11Clipboard, ServesAForeignRequestor) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the process owner and a second connection that requests the selection (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    const std::string expected = "served \xC3\xA9\nline";
    clipboard->set_text(expected);
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionRequestor requestor;
    ASSERT_TRUE(requestor.ready());
    // act the requestor asks for the targets, the text and an unsupported target, which the app loop serves
    std::vector<xcb_atom_t> targets;
    std::string text;
    std::string unsupported;
    bool unsupported_refused = false;
    std::atomic<bool> finished{false};
    std::thread reader([&] {
        targets = requestor.read_targets();
        text = requestor.read(requestor.atoms().utf8);
        unsupported = requestor.read(requestor.atoms().incr);
        unsupported_refused = requestor.refused();
        finished = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!finished.load() && std::chrono::steady_clock::now() < deadline) {
        while (xcb_generic_event_t* event = xcb_poll_for_event(connection->connection())) {
            x11::dispatch_x11_event(event);
            std::free(event);
        }
        xcb_flush(connection->connection());
        pollfd display = {connection->fd(), POLLIN, 0};
        (void)poll(&display, 1, 10);
    }
    reader.join();
    // assert the target list named every text target and the text arrived exactly (§3.5)
    ASSERT_TRUE(finished.load());
    EXPECT_NE(std::find(targets.begin(), targets.end(), requestor.atoms().utf8), targets.end());
    EXPECT_NE(std::find(targets.begin(), targets.end(), requestor.atoms().string), targets.end());
    EXPECT_NE(std::find(targets.begin(), targets.end(), requestor.atoms().text), targets.end());
    EXPECT_EQ(text, expected);
    // assert the unsupported target was refused, which the requestor reads as no text (§3.5)
    EXPECT_TRUE(unsupported.empty());
    EXPECT_TRUE(unsupported_refused);
    clipboard->set_text("");
}

TEST(X11Clipboard, ServesTheLatin1Targets) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange an own copy whose accent only UTF-8 represents exactly (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("caf\xC3\xA9");
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionRequestor requestor;
    ASSERT_TRUE(requestor.ready());
    // act the requestor asks for STRING and TEXT, which the owner converts to latin1
    std::string latin1;
    std::string legacy;
    std::atomic<bool> finished{false};
    std::thread reader([&] {
        latin1 = requestor.read(requestor.atoms().string);
        legacy = requestor.read(requestor.atoms().text);
        finished = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!finished.load() && std::chrono::steady_clock::now() < deadline) {
        while (xcb_generic_event_t* event = xcb_poll_for_event(connection->connection())) {
            x11::dispatch_x11_event(event);
            std::free(event);
        }
        xcb_flush(connection->connection());
        pollfd display = {connection->fd(), POLLIN, 0};
        (void)poll(&display, 1, 10);
    }
    reader.join();
    // assert both targets carried the single latin1 byte, which the fallback reads (§3.5)
    ASSERT_TRUE(finished.load());
    EXPECT_EQ(latin1, "caf\xE9");
    EXPECT_EQ(legacy, "caf\xE9");
    clipboard->set_text("");
}

TEST(X11Clipboard, ServesTheLatin1ReplacementBranches) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange a copy with multibyte, invalid, broken and truncated sequences (§3.5)
    const std::string source = "caf\xC3\xA9 \xE2\x82\xAC \xF0\x9F\x98\x80 \xFF \xC3\x28 \xC3";
    const std::string expected = "caf\xE9 ? ? ? ? ?";
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text(source);
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionRequestor requestor;
    ASSERT_TRUE(requestor.ready());
    // act the requestor reads the latin1 target, which replaces every unrepresentable character
    std::string latin1;
    std::atomic<bool> finished{false};
    std::thread reader([&] {
        latin1 = requestor.read(requestor.atoms().string);
        finished = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!finished.load() && std::chrono::steady_clock::now() < deadline) {
        while (xcb_generic_event_t* event = xcb_poll_for_event(connection->connection())) {
            x11::dispatch_x11_event(event);
            std::free(event);
        }
        xcb_flush(connection->connection());
        pollfd display = {connection->fd(), POLLIN, 0};
        (void)poll(&display, 1, 10);
    }
    reader.join();
    // assert every unrepresentable character became a question mark (§3.5)
    ASSERT_TRUE(finished.load());
    EXPECT_EQ(latin1, expected);
    clipboard->set_text("");
}

TEST(X11Clipboard, ServesAnIncrementalSelection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange a large own copy, which the requestor reads through the incr handshake (§3.5)
    std::string large(256 * 1024, 'a');
    large += "\xC3\xA9";
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text(large);
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionRequestor requestor;
    ASSERT_TRUE(requestor.ready());
    // act the requestor reads the text, which the app loop serves in chunks
    std::string text;
    std::atomic<bool> finished{false};
    std::thread reader([&] {
        text = requestor.read(requestor.atoms().utf8);
        finished = true;
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!finished.load() && std::chrono::steady_clock::now() < deadline) {
        // a property of another window is ignored while a reply is in flight (§3.5)
        xcb_property_notify_event_t foreign{};
        foreign.response_type = XCB_PROPERTY_NOTIFY;
        foreign.window = XCB_NONE;
        (void)x11::dispatch_clipboard_event(reinterpret_cast<xcb_generic_event_t*>(&foreign));
        while (xcb_generic_event_t* event = xcb_poll_for_event(connection->connection())) {
            x11::dispatch_x11_event(event);
            std::free(event);
        }
        xcb_flush(connection->connection());
        pollfd display = {connection->fd(), POLLIN, 0};
        (void)poll(&display, 1, 10);
    }
    reader.join();
    // assert every chunk arrived, which no truncation survives (§3.5)
    ASSERT_TRUE(finished.load());
    EXPECT_EQ(text, large);
    clipboard->set_text("");
}

TEST(X11Clipboard, ADestroyedClipboardReleasesTheSelection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the shared connection outlives the clipboard, so its destructor alone drops the selection (§3.5)
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionRequestor requestor;
    ASSERT_TRUE(requestor.ready());
    // arrange a copied text, whose owner the process clipboard holds (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("owned");
    ASSERT_TRUE(clipboard->has_text());
    // act the installed factory is reinstalled, which drops the held clipboard and runs its destructor
    set_clipboard_factory(clipboard_factory());
    // assert the server reports no owner, which the destruction released (§3.5)
    const xcb_get_selection_owner_cookie_t owner_cookie = xcb_get_selection_owner(connection->connection(), requestor.atoms().clipboard);
    xcb_get_selection_owner_reply_t* owner_reply = xcb_get_selection_owner_reply(connection->connection(), owner_cookie, nullptr);
    ASSERT_NE(owner_reply, nullptr);
    EXPECT_EQ(owner_reply->owner, XCB_NONE);
    std::free(owner_reply);
    // assert a requestor is answered with a refusal, which no owner leaves (§3.5)
    EXPECT_TRUE(requestor.read(requestor.atoms().utf8).empty());
    EXPECT_TRUE(requestor.refused());
    // assert the clipboard rebuilt on next use starts empty (§3.5)
    Clipboard* rebuilt = process_clipboard();
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_FALSE(rebuilt->has_text());
    EXPECT_TRUE(rebuilt->text().empty());
}

TEST(X11Clipboard, ADestroyedClipboardKeepsAForeignSelection) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the shared connection, which outlives the clipboard it created (§3.5)
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("owned");
    // arrange a foreign owner that takes the selection while ours still records it (§3.5)
    TestSelectionOwner owner("foreign", {"UTF8_STRING"});
    ASSERT_TRUE(owner.ready());
    // arrange the server processed the foreign transfer, which the owner query waits for (§3.5)
    xcb_window_t observed = XCB_NONE;
    for (int attempt = 0; attempt < 100 && observed != owner.window(); attempt++) {
        const xcb_get_selection_owner_cookie_t cookie = xcb_get_selection_owner(connection->connection(), owner.atoms().clipboard);
        xcb_get_selection_owner_reply_t* reply = xcb_get_selection_owner_reply(connection->connection(), cookie, nullptr);
        if (reply != nullptr) {
            observed = reply->owner;
            std::free(reply);
        }
    }
    ASSERT_EQ(observed, owner.window());
    // act the clipboard is destroyed, which must not revoke the foreign owner
    set_clipboard_factory(clipboard_factory());
    // assert the foreign owner still holds the selection (§3.5)
    const xcb_get_selection_owner_cookie_t owner_cookie = xcb_get_selection_owner(connection->connection(), owner.atoms().clipboard);
    xcb_get_selection_owner_reply_t* owner_reply = xcb_get_selection_owner_reply(connection->connection(), owner_cookie, nullptr);
    ASSERT_NE(owner_reply, nullptr);
    EXPECT_EQ(owner_reply->owner, owner.window());
    std::free(owner_reply);
    // assert the foreign text remains readable, which no destroy revoked (§3.5)
    TestSelectionRequestor requestor;
    ASSERT_TRUE(requestor.ready());
    EXPECT_EQ(requestor.read(requestor.atoms().utf8), "foreign");
    // assert the clipboard rebuilds on the held connection, which the next test reuses (§3.5)
    ASSERT_NE(process_clipboard(), nullptr);
}

TEST(X11Clipboard, APasteKeepsWindowEvents) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange an application window, whose listener records the events the loop dispatches (§5.3)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    WindowOptions options;
    options.title = "albor-x11-clipboard-events";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    X11TestListener listener;
    window->set_listener(&listener);
    window->show();
    const xcb_window_t app_window = static_cast<xcb_window_t>(reinterpret_cast<std::uintptr_t>(window->native_window_handle().object()));
    ASSERT_NE(app_window, 0u);
    // arrange an owner that queues a motion event before the selection notify (§3.5)
    TestSelectionOwner owner("evented", {"UTF8_STRING"}, false, app_window);
    ASSERT_TRUE(owner.ready());
    // act the paste waits, which stashes the motion event for the loop
    ASSERT_TRUE(clipboard->has_text());
    const std::string text = clipboard->text();
    // act the stashed event is drained, which the normal dispatcher routes
    x11::drain_clipboard_pending_events();
    // assert the text arrived and the window event was not dropped (§3.5)
    EXPECT_EQ(text, "evented");
    bool moved = false;
    for (const Event& event : listener.events) {
        if (event.kind == EventKind::PointerMove)
            moved = true;
    }
    EXPECT_TRUE(moved);
    window->close();
    clipboard->set_text("");
}

TEST(X11Clipboard, ADestroyedClipboardFreesStashedWindowEvents) {
    // arrange only an x11 display, which a wayland session does not reach (§5.3)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    // arrange the shared connection, which outlives the clipboard it created (§3.5)
    const std::shared_ptr<x11::X11Connection> connection = x11::X11Connection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    WindowOptions options;
    options.title = "albor-x11-clipboard-stash";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    X11TestListener listener;
    window->set_listener(&listener);
    window->show();
    const xcb_window_t app_window = static_cast<xcb_window_t>(reinterpret_cast<std::uintptr_t>(window->native_window_handle().object()));
    ASSERT_NE(app_window, 0u);
    // arrange an owner that queues a motion event before the selection notify (§3.5)
    TestSelectionOwner owner("evented", {"UTF8_STRING"}, false, app_window);
    ASSERT_TRUE(owner.ready());
    // act the paste stashes the motion event and the clipboard is destroyed before the loop drains it
    ASSERT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "evented");
    set_clipboard_factory(clipboard_factory());
    // assert the rebuilt clipboard is usable, which the freed stash does not disturb (§3.5)
    Clipboard* rebuilt = process_clipboard();
    ASSERT_NE(rebuilt, nullptr);
    EXPECT_TRUE(rebuilt->ready());
    window->close();
}
