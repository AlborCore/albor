#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <poll.h>
#include <unistd.h>

#include <wayland-client.h>

#include <gtest/gtest.h>

#include "albor/core/clipboard.h"
#include "albor/core/geometry.h"
#include "albor/platform/linux/wayland/wayland_connection.linux.h"
#include "albor/ui/ui_event.h"
#include "albor/widgets/text_field.h"
#include "albor/window/platform_window.h"
#include "albor/window/window_options.h"

using namespace albor;

namespace
{
    // the selection source a test publishes on the shared seat, which the clipboard reads as a foreign offer (§3.5)
    class TestSelectionSource
    {
    public:
        // build the source over the shared connection, which the focused window already drives (§3.5)
        explicit TestSelectionSource(std::shared_ptr<wayland::WaylandConnection> connection) :
            m_connection(std::move(connection)) {
            // a seat that refused a data device carries no source, which publish reports (§3.5)
            m_device = wl_data_device_manager_get_data_device(m_connection->data_devices(), m_connection->seat());
            // a device that came up carries its listener and its version, which the release reads (§3.5)
            if (m_device != nullptr) {
                wl_data_device_add_listener(m_device, &DEVICE_LISTENER, this);
                m_device_version = wl_proxy_get_version(reinterpret_cast<wl_proxy*>(m_device));
            }
        }

        ~TestSelectionSource() {
            // the extra device is released first, so no further offer reaches it (§3.5)
            if (m_device != nullptr) {
                if (m_device_version >= 2)
                    wl_data_device_release(m_device);
                else
                    wl_proxy_destroy(reinterpret_cast<wl_proxy*>(m_device));
            }
            // the source is destroyed next, which clears the selection only while this double owns it (§3.5)
            if (m_source != nullptr)
                wl_data_source_destroy(m_source);
            // the requests are sent, because the next test owns the dispatch (§3.5)
            m_connection->flush();
        }

        TestSelectionSource(const TestSelectionSource&) = delete;
        TestSelectionSource& operator=(const TestSelectionSource&) = delete;
        TestSelectionSource(TestSelectionSource&&) = delete;
        TestSelectionSource& operator=(TestSelectionSource&&) = delete;

        // publish the text under the advertised flavours, which the clipboard reads as a foreign selection (§3.5)
        bool publish(const std::vector<std::string>& mimes, std::string text) {
            // a device the seat refused cannot own a selection, which the test reports (§3.5)
            if (m_device == nullptr)
                return false;
            // a serial from the focused window is what the compositor accepts, which the test waits for (§3.5)
            const std::uint32_t serial = m_connection->last_input_serial();
            if (serial == 0)
                return false;
            // the previous source is destroyed, because a selection replaces rather than adds (§3.5)
            if (m_source != nullptr) {
                wl_data_source_destroy(m_source);
                m_source = nullptr;
            }
            // the text is kept, which the send event writes to the requestor (§3.5)
            m_text = std::move(text);
            // the last flavour is cleared, which the next transfer records (§3.5)
            m_last_mime.clear();
            // the source carries the text, which the compositor reads on a paste (§3.5)
            m_source = wl_data_device_manager_create_data_source(m_connection->data_devices());
            // a source the compositor refused leaves the selection unchanged (§3.5)
            if (m_source == nullptr)
                return false;
            // the source listener serves the send, installed with this double (§3.5)
            wl_data_source_add_listener(m_source, &SOURCE_LISTENER, this);
            // every flavour the test named is offered, which the clipboard selects from (§3.5)
            for (const std::string& mime : mimes)
                wl_data_source_offer(m_source, mime.c_str());
            // the selection is set, which the compositor announces to the focused client (§3.5)
            wl_data_device_set_selection(m_device, m_source, serial);
            return true;
        }

        // dispatch the connection once without blocking, which the tests interleave with their asserts (§3.5)
        void pump() {
            // the events that already arrived are dispatched before the wait (§3.5)
            m_connection->dispatch_pending();
            // the requests are sent, which the compositor answers (§3.5)
            m_connection->flush();
            // the display is waited on briefly, which keeps the pump bounded (§3.5)
            pollfd display = {m_connection->fd(), POLLIN, 0};
            (void)poll(&display, 1, 10);
            // the readable display is read and dispatched, which the offer and its transfer need (§3.5)
            m_connection->dispatch();
        }

        // hand out the serial the focused window earned, which a source needs (§3.5)
        [[nodiscard]] std::uint32_t serial() const { return m_connection->last_input_serial(); }

        // hand out the flavour the clipboard requested, which the transfer proves (§3.5)
        [[nodiscard]] const std::string& last_mime() const { return m_last_mime; }

        // hand out how many selections the extra device saw, which a clear must advance (§3.5)
        [[nodiscard]] std::size_t selection_count() const { return m_selection_count; }

        // report whether this double still owns the selection, which a clear cancels (§3.5)
        [[nodiscard]] bool owns_selection() const { return m_source != nullptr; }

    private:
        // the offer the extra device announced, which the selection event releases (§3.5)
        static void on_data_offer(void*, wl_data_device*, wl_data_offer*) {
            // the selection event carries the offer, which the double destroys there (§3.5)
        }

        // the drag and drop session entering the surface, which the extra device never reads (§3.5)
        static void on_device_enter(void*, wl_data_device*, std::uint32_t, wl_surface*, wl_fixed_t, wl_fixed_t, wl_data_offer*) {}

        // the drag and drop events the extra device never reads, which carry nothing (§3.5)
        static void on_device_nothing(void*, wl_data_device*) {}

        // the motion of a drag and drop session, which the extra device never reads (§3.5)
        static void on_device_motion(void*, wl_data_device*, std::uint32_t, wl_fixed_t, wl_fixed_t) {}

        // the selection the extra device announced, which records the change and releases its offer (§3.5)
        static void on_selection(void* data, wl_data_device*, wl_data_offer* offer) {
            // the double is the device's own state, which the selection records (§3.5)
            TestSelectionSource* self = static_cast<TestSelectionSource*>(data);
            // the announced selection advances the count, which a clear must move (§3.5)
            self->m_selection_count++;
            // an offer the compositor named is destroyed, because the double does not read it (§3.5)
            if (offer != nullptr)
                wl_data_offer_destroy(offer);
        }

        // the listener set of the extra device, which only releases the offers it receives (§3.5)
        static constexpr wl_data_device_listener DEVICE_LISTENER = {&on_data_offer, &on_device_enter, &on_device_nothing, &on_device_motion, &on_device_nothing, &on_selection};

        // the flavour the compositor asked the source to write, which the test records (§3.5)
        static void on_source_send(void* data, wl_data_source*, const char* mime, std::int32_t fd) {
            // the double is the source's own state, which the send reads (§3.5)
            TestSelectionSource* source = static_cast<TestSelectionSource*>(data);
            // the flavour is kept, which a test asserts the clipboard requested (§3.5)
            source->m_last_mime = mime != nullptr ? mime : "";
            // the text is written once, which the requestor reads until EOF (§3.5)
            std::size_t written = 0;
            while (written < source->m_text.size()) {
                // the bytes are written in one go, which the descriptor takes (§3.5)
                const std::ptrdiff_t sent = write(fd, source->m_text.data() + written, source->m_text.size() - written);
                // a write that failed ends the transfer, which the requestor reads as empty (§3.5)
                if (sent <= 0)
                    break;
                // the written count advances, which the loop steers by (§3.5)
                written += static_cast<std::size_t>(sent);
            }
            // the descriptor is closed, because the transfer is done (§3.5)
            close(fd);
        }

        // the source the compositor cancelled, which a newer selection replaced (§3.5)
        static void on_source_cancelled(void* data, wl_data_source* source) {
            // the double is the source's own state, which the cancel reads (§3.5)
            TestSelectionSource* self = static_cast<TestSelectionSource*>(data);
            // the source is forgotten when it is the current one, which a newer copy replaced (§3.5)
            if (self->m_source == source)
                self->m_source = nullptr;
            // the proxy is destroyed, because the compositor ended its ownership (§3.5)
            wl_data_source_destroy(source);
        }

        // the target of a deprecated negotiation, which no test path reads (§3.5)
        static void on_source_target(void*, wl_data_source*, const char*) {}

        // the drag and drop outcomes, which the test source never starts (§3.5)
        static void on_source_nothing(void*, wl_data_source*) {}

        // the selected action of a drag and drop, which the test source never starts (§3.5)
        static void on_source_action(void*, wl_data_source*, std::uint32_t) {}

        // the listener set of the source, which serves the send of a paste (§3.5)
        static constexpr wl_data_source_listener SOURCE_LISTENER = {&on_source_target, &on_source_send, &on_source_cancelled, &on_source_nothing, &on_source_nothing, &on_source_action};

        // the shared connection the double borrows, which the focused window drives (§3.5)
        std::shared_ptr<wayland::WaylandConnection> m_connection;

        // the extra data device the source is set through, which the window does not own (§3.5)
        wl_data_device* m_device = nullptr;

        // the version the extra device was created at, which caps its release request (§3.5)
        std::uint32_t m_device_version = 0;

        // the source this double published, which the clipboard reads as a foreign offer (§3.5)
        wl_data_source* m_source = nullptr;

        // the text the source writes on a send (§3.5)
        std::string m_text;

        // the flavour the clipboard last requested, which a test asserts (§3.5)
        std::string m_last_mime;

        // how many selections the extra device saw, which a clear must advance (§3.5)
        std::size_t m_selection_count = 0;
    };
} // namespace

TEST(WaylandClipboard, ReadsAForeignSelection) {
    // arrange the process clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    ASSERT_TRUE(clipboard->ready());
    WindowOptions options;
    options.title = "albor-wayland-clipboard-foreign";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    ASSERT_TRUE(window->visible());
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    // act the foreign source publishes text, which the clipboard reads through the selection offer
    const std::string expected = "Albor \xC3\xA9\nsecond line";
    ASSERT_TRUE(source.publish({"text/plain;charset=utf-8"}, expected));
    std::string text;
    for (int attempt = 0; attempt < 20 && text != expected; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    // assert the text and the flavour survived the transfer (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(text, expected);
    EXPECT_EQ(source.last_mime(), "text/plain;charset=utf-8");
    // act the field pastes the same selection through the process clipboard (§8.3)
    TextField field(nullptr, nullptr, "");
    field.set_multiline(true);
    Event paste{.kind = EventKind::KeyDown, .key = Key::V};
    paste.modifiers.control = true;
    field.dispatch_event(paste);
    // assert the field carries the text the clipboard read (§3.5)
    EXPECT_EQ(field.value(), expected);
    EXPECT_TRUE(paste.handled);
    window->close();
}

TEST(WaylandClipboard, ReadsPlainTextOnly) {
    // arrange the clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-plain";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    // act the source advertises the plain flavour only, which the receive request must name
    ASSERT_TRUE(source.publish({"text/plain"}, "plain"));
    std::string text;
    for (int attempt = 0; attempt < 20 && text != "plain"; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    // assert the plain flavour was requested, which a hardcoded utf8 request would miss (§3.5)
    EXPECT_EQ(text, "plain");
    EXPECT_EQ(source.last_mime(), "text/plain");
    window->close();
}

TEST(WaylandClipboard, ReadsUtf8StringOnly) {
    // arrange the clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-utf8";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    // act the source advertises the compatibility flavour only, which the receive request must name
    ASSERT_TRUE(source.publish({"UTF8_STRING"}, "utf8"));
    std::string text;
    for (int attempt = 0; attempt < 20 && text != "utf8"; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    // assert the compatibility flavour was requested, which a hardcoded request would miss (§3.5)
    EXPECT_EQ(text, "utf8");
    EXPECT_EQ(source.last_mime(), "UTF8_STRING");
    window->close();
}

TEST(WaylandClipboard, ReadsLegacyTextOnly) {
    // arrange the clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-legacy";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    // act the source advertises the legacy flavour only, which the receive request must name
    ASSERT_TRUE(source.publish({"TEXT"}, "legacy"));
    std::string text;
    for (int attempt = 0; attempt < 20 && text != "legacy"; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    // assert the legacy flavour was requested, which the preference order must reach last (§3.5)
    EXPECT_EQ(text, "legacy");
    EXPECT_EQ(source.last_mime(), "TEXT");
    window->close();
}

TEST(WaylandClipboard, PrefersUtf8OverTheLegacyFlavour) {
    // arrange the clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-preference";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    // act the source advertises the legacy and compatibility flavours together, which the order decides
    ASSERT_TRUE(source.publish({"TEXT", "UTF8_STRING"}, "preferred"));
    std::string text;
    for (int attempt = 0; attempt < 20 && text != "preferred"; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    // assert the compatibility flavour won, which the preference order puts before the legacy one (§3.5)
    EXPECT_EQ(text, "preferred");
    EXPECT_EQ(source.last_mime(), "UTF8_STRING");
    window->close();
}

TEST(WaylandClipboard, IgnoresASelectionWithNoTextFlavour) {
    // arrange the clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-opaque";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    // act the source advertises a flavour no paste can read, which the clipboard must ignore
    ASSERT_TRUE(source.publish({"application/x-albor-clipboard-test"}, "opaque"));
    for (int attempt = 0; attempt < 20; ++attempt)
        source.pump();
    // assert the selection carries no text, which an empty paste reports (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
    window->close();
}

TEST(WaylandClipboard, ReplacesTheSelection) {
    // arrange the clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-replace";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    ASSERT_TRUE(source.publish({"text/plain;charset=utf-8"}, "first"));
    std::string text;
    for (int attempt = 0; attempt < 20 && text != "first"; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    ASSERT_EQ(text, "first");
    // act the window earns a fresh serial, which a replacement selection needs
    const std::uint32_t first_serial = source.serial();
    window->hide();
    window->show();
    for (int attempt = 0; attempt < 100 && source.serial() == first_serial; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), first_serial);
    // act the source publishes a second selection, which replaces the first offer
    ASSERT_TRUE(source.publish({"text/plain;charset=utf-8"}, "second"));
    text.clear();
    for (int attempt = 0; attempt < 20 && text != "second"; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    // assert the clipboard read the replacement rather than the first offer (§3.5)
    EXPECT_EQ(text, "second");
    window->close();
}

TEST(WaylandClipboard, OwnCopyRoundTrips) {
    // arrange the clipboard and a focused window, which the copy serial comes from (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-own";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    // act the clipboard copies its own text, which a paste must read back
    clipboard->set_text("own text");
    for (int attempt = 0; attempt < 20; ++attempt)
        source.pump();
    // assert the copy survives the dispatch, which the own record answers after the offer arrives (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "own text");
    // act the window earns a fresh serial, which the empty copy needs to replace the selection
    const std::uint32_t serial_before = source.serial();
    window->hide();
    window->show();
    for (int attempt = 0; attempt < 100 && source.serial() == serial_before; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), serial_before);
    const std::size_t selections_before = source.selection_count();
    // act the own source is replaced by an empty copy, which clears the text it carried
    clipboard->set_text("");
    for (int attempt = 0; attempt < 50; ++attempt)
        source.pump();
    // assert the empty source reached the seat, which no longer advertises text (§3.5)
    EXPECT_GT(source.selection_count(), selections_before);
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
    // the process clipboard is rebuilt, because the test leaves an own source selected (§3.5)
    const ClipboardFactory factory = clipboard_factory();
    set_clipboard_factory(factory);
    window->close();
}

TEST(WaylandClipboard, OwnCopySurvivesFocusRegain) {
    // arrange the clipboard and a focused window, which the copy serial comes from (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-regain";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    clipboard->set_text("own text");
    for (int attempt = 0; attempt < 20; ++attempt)
        source.pump();
    ASSERT_EQ(clipboard->text(), "own text");
    // act the window loses and regains focus, which replays the selection
    const std::uint32_t serial_before = source.serial();
    window->hide();
    window->show();
    for (int attempt = 0; attempt < 100 && source.serial() == serial_before; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), serial_before);
    for (int attempt = 0; attempt < 50; ++attempt)
        source.pump();
    // assert the own text survives the replay, which the own record and its offer agree on (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "own text");
    // the process clipboard is rebuilt, because the test leaves an own source selected (§3.5)
    const ClipboardFactory factory = clipboard_factory();
    set_clipboard_factory(factory);
    window->close();
}

TEST(WaylandClipboard, AnEmptyCopyClearsTheSelection) {
    // arrange the clipboard and a focused window, which the source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-empty";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    ASSERT_TRUE(source.publish({"text/plain;charset=utf-8"}, "foreign"));
    for (int attempt = 0; attempt < 100 && !clipboard->has_text(); ++attempt)
        source.pump();
    ASSERT_TRUE(clipboard->has_text());
    // act the window earns a fresh serial, which the empty copy needs to replace the selection
    const std::uint32_t serial_before = source.serial();
    window->hide();
    window->show();
    for (int attempt = 0; attempt < 100 && source.serial() == serial_before; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), serial_before);
    const std::size_t selections_before = source.selection_count();
    // act the clipboard copies nothing, which clears the selection at the compositor
    clipboard->set_text("");
    for (int attempt = 0; attempt < 50; ++attempt)
        source.pump();
    // assert the compositor replaced the foreign selection, which no longer owns the seat (§3.5)
    EXPECT_GT(source.selection_count(), selections_before);
    EXPECT_FALSE(source.owns_selection());
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
    // the process clipboard is rebuilt, because the test leaves the empty own source selected (§3.5)
    const ClipboardFactory factory = clipboard_factory();
    set_clipboard_factory(factory);
    window->close();
}

TEST(WaylandClipboard, LosingFocusStopsTheRead) {
    // arrange the clipboard and a focused window, which the foreign source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-focus";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    ASSERT_TRUE(source.publish({"text/plain;charset=utf-8"}, "focus"));
    for (int attempt = 0; attempt < 100 && !clipboard->has_text(); ++attempt)
        source.pump();
    ASSERT_TRUE(clipboard->has_text());
    // act the window is hidden, which takes keyboard focus from the client
    window->hide();
    for (int attempt = 0; attempt < 100 && clipboard->has_text(); ++attempt)
        source.pump();
    // assert an unfocused client does not read the offer, which the protocol invalidated (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
    window->close();
}

TEST(WaylandClipboard, AnUnfocusedCopyIsRefused) {
    // arrange the clipboard and a focused window, which the foreign source shares the seat with (§3.5)
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    WindowOptions options;
    options.title = "albor-wayland-clipboard-unfocused";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    TestSelectionSource source(connection);
    for (int attempt = 0; attempt < 100 && source.serial() == 0; ++attempt)
        source.pump();
    ASSERT_NE(source.serial(), 0u);
    ASSERT_TRUE(source.publish({"text/plain;charset=utf-8"}, "foreign"));
    for (int attempt = 0; attempt < 100 && !clipboard->has_text(); ++attempt)
        source.pump();
    ASSERT_TRUE(clipboard->has_text());
    // act the window loses focus and the clipboard is asked to copy, which no focus serial can authorize
    window->hide();
    for (int attempt = 0; attempt < 20; ++attempt)
        source.pump();
    clipboard->set_text("hidden copy");
    for (int attempt = 0; attempt < 20; ++attempt)
        source.pump();
    // assert the hidden copy was refused, which leaves the foreign selection in place
    EXPECT_FALSE(clipboard->has_text());
    window->show();
    std::string text;
    for (int attempt = 0; attempt < 100 && text != "foreign"; ++attempt) {
        source.pump();
        text = clipboard->text();
    }
    EXPECT_EQ(text, "foreign");
    EXPECT_TRUE(source.owns_selection());
    window->close();
}
