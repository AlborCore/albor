#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <wayland-client.h>

#include <gtest/gtest.h>

#include "albor/core/clipboard.h"
#include "albor/core/env.h"
#include "albor/platform/linux/common/input_normalization.h"
#include "albor/platform/linux/wayland/event_loop.h"
#include "albor/platform/linux/wayland/icon_buffers.h"
#include "albor/platform/linux/wayland/native_surface.linux.h"
#include "albor/platform/linux/wayland/platform_window.h"
#include "albor/platform/linux/wayland/wayland_connection.linux.h"
#include "albor/render/icon_set.h"
#include "albor/render/render-blend2d/blend2d_renderer_backend.h"
#include "albor/render/resource_factory.h"
#include "albor/ui/ui_event.h"
#include "albor/window/platform_window.h"
#include "albor/window/window_metrics.h"
#include "albor/window/window_options.h"

using namespace albor;

namespace
{
    // the listener a test window reports its events through, which the framework never owns (§5.3)
    class TestWindowListener final : public PlatformWindowListener
    {
    public:
        // every resize the platform reported, which a show and a resize raise (§5.3)
        std::size_t resizes = 0;

        // every close request the platform raised, which a compositor close would reach (§5.2)
        std::size_t close_requests = 0;

        // every close the platform reported, which a granted request follows (§5.2)
        std::size_t closed = 0;

        // every frame the pacing source raised, which an event loop tick would reach (§4.3)
        std::size_t frames = 0;

        // every normalized input event the platform raised, which the pointer and keyboard tests read (§8.3)
        std::size_t events = 0;

        // the last normalized event, which a forwarded press is compared through (§5.2)
        Event last_event{};

        // every focus loss the platform reported, which a drag cancellation follows (§8.3)
        std::size_t focus_losses = 0;

        // every appearance change the platform reported, which a portal setting change raises (§8.4)
        std::size_t appearance_changes = 0;

        // override: count the resize, which a show and a set_size raise (§5.3)
        void on_platform_resize(const WindowMetrics&) override { resizes++; }

        // override: grant every close a compositor asks for, which the test window expects (§5.2)
        bool on_platform_close_request() override {
            close_requests++;
            return true;
        }

        // override: count the close the platform reported (§5.2)
        void on_platform_closed() override { closed++; }

        // override: count the frame the pacing source raised (§4.3)
        void on_platform_frame() override { frames++; }

        // override: count the normalized input event and keep it, which a forwarded press is read through (§8.3)
        void on_platform_event(const Event& event) override {
            events++;
            last_event = event;
        }

        // override: count the focus loss (§8.3)
        void on_platform_focus_lost() override { focus_losses++; }

        // override: ignore the pointer exit, which only a compositor pointer raises (§8.3)
        void on_platform_pointer_exited() override {}

        // override: count the appearance change (§8.4)
        void on_platform_appearance_changed(const SystemAppearance&) override { appearance_changes++; }
    };
} // namespace

TEST(WaylandPlatform, TheVerticalScrollAxisIsTheOneWheelEventsCarry) {
    // assert the wheel batch slot is the protocol's vertical scroll, which was once the horizontal value (§8.3)
    EXPECT_EQ(wayland_vertical_axis_index(), WL_POINTER_AXIS_VERTICAL_SCROLL);
    // assert the protocol's vertical scroll is the axis the adapter accepts (§8.3)
    EXPECT_TRUE(wayland_axis_is_vertical(WL_POINTER_AXIS_VERTICAL_SCROLL));
    // assert a horizontal scroll is not mistaken for a vertical wheel (§8.3)
    EXPECT_FALSE(wayland_axis_is_vertical(WL_POINTER_AXIS_HORIZONTAL_SCROLL));
}

TEST(WaylandPlatform, RefusesAWindowWithoutACompositor) {
    // arrange a display name that cannot connect, which the adapter must refuse (§5.3)
    const std::optional<std::string> saved_display = albor::core::get_environment_variable("WAYLAND_DISPLAY");
    const std::string saved = saved_display.value_or("");
    setenv("WAYLAND_DISPLAY", "/nonexistent-albor-wayland", 1);
    WindowOptions options;
    options.title = "albor-wayland-refusal";
    options.size = Size{200.0f, 120.0f};
    // act
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert no compositor leaves no window, which the null reports (§5.3)
    EXPECT_EQ(window, nullptr);
    // the display name is restored, which the window tests connect through (§5.3)
    if (saved.empty())
        unsetenv("WAYLAND_DISPLAY");
    else
        setenv("WAYLAND_DISPLAY", saved.c_str(), 1);
}

TEST(WaylandPlatform, CreatesShowsResizesAndClosesAWindow) {
    // arrange a normal window under the headless compositor the suite runs against (§5.3)
    WindowOptions options;
    options.title = "albor-wayland-window";
    options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    TestWindowListener listener;
    window->set_listener(&listener);
    // act the window is shown, which maps its surface and reports its metrics (§5.3)
    window->show();
    // assert the window is on screen and carries a valid renderer handle (§5.3, §3.5)
    EXPECT_TRUE(window->visible());
    EXPECT_TRUE(window->native_handle().valid());
    const WindowMetrics shown = window->metrics();
    EXPECT_GT(shown.logical_size.width, 0.0f);
    EXPECT_GT(shown.logical_size.height, 0.0f);
    // act the window asks for another frame, which the pacing source owns (§4.3)
    window->request_frame();
    // assert the request is recorded until the frame is drawn (§4.3)
    EXPECT_TRUE(window->frame_requested());
    // act the window is resized, which the compositor applies through a configure (§5.3)
    window->set_size(Size{300.0f, 200.0f});
    // assert the metrics follow the requested logical extent (§5.3)
    EXPECT_FLOAT_EQ(window->metrics().logical_size.width, 300.0f);
    EXPECT_FLOAT_EQ(window->metrics().logical_size.height, 200.0f);
    // act the window is hidden, which detaches its buffer (§5.3)
    window->hide();
    // assert the window is off screen (§5.3)
    EXPECT_FALSE(window->visible());
    // act the framework closes the window, which raises no close request (§5.2)
    window->close();
    // assert the close detached the surface and left no pending frame (§5.2, §4.3)
    EXPECT_FALSE(window->visible());
    EXPECT_FALSE(window->frame_requested());
    // assert the platform reported the resize it applied (§5.3)
    EXPECT_GT(listener.resizes, 0u);
}

TEST(WaylandPlatform, TheAdapterAppliesTheConfiguredApplicationId) {
    // arrange a normal window with the identity a desktop entry names (§5.3)
    WindowOptions options;
    options.title = "albor-wayland-app-id";
    options.size = Size{200.0f, 120.0f};
    options.application_id = "org.albor.tests.window";
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // assert the client cannot query a toplevel's app id, so this asserts the value the adapter applied (§5.3)
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(window->application_id(), "org.albor.tests.window");
}

TEST(WaylandPlatform, AWindowWithoutAnApplicationIdKeepsTheDefault) {
    // arrange a normal window that names no identity (§5.3)
    WindowOptions options;
    options.title = "albor-wayland-default-app-id";
    options.size = Size{200.0f, 120.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(window->application_id(), "albor");
}

TEST(WaylandPlatform, AToplevelIconCarriesOneBufferPerSquareSize) {
    // arrange an icon set with two square sizes, which the protocol carries as separate buffers (§5.1)
    ResourceFactory factory;
    std::vector<std::uint8_t> small_pixels(4u * 4u * 4u, 0);
    // the first pixel is premultiplied translucent, which the conversion keeps under the alpha (§5.1)
    small_pixels[0] = 8;
    small_pixels[1] = 16;
    small_pixels[2] = 24;
    small_pixels[3] = 128;
    // the second pixel is opaque, so the unchanged channel path is covered too (§5.1)
    small_pixels[4] = 10;
    small_pixels[5] = 20;
    small_pixels[6] = 30;
    small_pixels[7] = 255;
    std::vector<std::uint8_t> large_pixels(8u * 8u * 4u, 0);
    const std::shared_ptr<const ImageResource> small = factory.create_image(4, 4, ImageFormat::RGBA8, small_pixels);
    const std::shared_ptr<const ImageResource> large = factory.create_image(8, 8, ImageFormat::RGBA8, large_pixels);
    const IconSet icons(std::vector<std::shared_ptr<const ImageResource>>{small, large});
    // act
    const std::vector<wayland::WaylandIconImage> images = wayland::toplevel_icon_images(icons);
    // assert one buffer per size, in the order the set supplied (§5.1)
    ASSERT_EQ(images.size(), 2u);
    EXPECT_EQ(images[0].extent, 4u);
    EXPECT_EQ(images[1].extent, 8u);
    // assert every pixel row of a buffer matches the square extent it declares (§5.1)
    ASSERT_EQ(images[0].pixels.size(), 16u);
    ASSERT_EQ(images[1].pixels.size(), 64u);
    // assert the premultiplied channels stay premultiplied in the argb word, which the compositor blends (§5.1)
    EXPECT_EQ(images[0].pixels[0], 0x80081018u);
    EXPECT_EQ(images[0].pixels[1], 0xFF0A141Eu);
}

TEST(WaylandPlatform, AToplevelIconDropsEverySizeTheProtocolCannotCarry) {
    // arrange a set that mixes a wide size with a square one, which the protocol accepts alone (§5.1)
    ResourceFactory factory;
    std::vector<std::uint8_t> wide_pixels(4u * 2u * 4u, 0);
    std::vector<std::uint8_t> square_pixels(2u * 2u * 4u, 0);
    const std::shared_ptr<const ImageResource> wide = factory.create_image(4, 2, ImageFormat::RGBA8, wide_pixels);
    const std::shared_ptr<const ImageResource> square = factory.create_image(2, 2, ImageFormat::RGBA8, square_pixels);
    const IconSet mixed(std::vector<std::shared_ptr<const ImageResource>>{wide, square});
    // act
    const std::vector<wayland::WaylandIconImage> images = wayland::toplevel_icon_images(mixed);
    // assert the non-square size is dropped and the square one is kept (§5.1)
    ASSERT_EQ(images.size(), 1u);
    EXPECT_EQ(images[0].extent, 2u);
    // assert an empty set names no buffer at all, which leaves the compositor default (§5.1)
    const IconSet empty(std::vector<std::shared_ptr<const ImageResource>>{});
    EXPECT_TRUE(wayland::toplevel_icon_images(empty).empty());
}

TEST(WaylandPlatform, AWindowCarriesTheIconSetItWasGiven) {
    // arrange a window whose options carry two square sizes (§5.1)
    ResourceFactory factory;
    std::vector<std::uint8_t> small_pixels(4u * 4u * 4u, 0);
    std::vector<std::uint8_t> large_pixels(8u * 8u * 4u, 0);
    const std::shared_ptr<const ImageResource> small = factory.create_image(4, 4, ImageFormat::RGBA8, small_pixels);
    const std::shared_ptr<const ImageResource> large = factory.create_image(8, 8, ImageFormat::RGBA8, large_pixels);
    WindowOptions options;
    options.title = "albor-wayland-icon";
    options.size = Size{200.0f, 120.0f};
    options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{small, large});
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // the window is shown, which maps a libdecor frame and creates its toplevel (§5.1, §5.3)
    ASSERT_NE(window, nullptr);
    window->show();
    // the compositor may not carry the protocol, which leaves the desktop entry as the only source (§5.1)
    if (!window->icon_protocol_active()) {
        // assert the absent global attaches nothing, which is the silent degradation of the shared connection (§5.1)
        EXPECT_TRUE(window->icon_buffer_extents().empty());
        EXPECT_FALSE(window->icon_attached());
        const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
        ASSERT_NE(connection, nullptr);
        EXPECT_EQ(wl_display_get_error(connection->display()), 0);
        GTEST_SKIP() << "the compositor does not advertise xdg-toplevel-icon-v1, so the attached icon is not asserted";
    }
    // assert the window carries both sizes, in the order the set supplied (§5.1)
    EXPECT_EQ(window->icon_buffer_extents(), (std::vector<std::size_t>{4u, 8u}));
    // assert the icon reached the toplevel, which the allocation alone would not prove (§5.1)
    EXPECT_TRUE(window->icon_attached());
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    EXPECT_EQ(wl_display_get_error(connection->display()), 0);
    window->close();
}

TEST(WaylandPlatform, AWindowIconOverridesTheApplicationIconForThatWindow) {
    // arrange two windows that name different icons, which each keeps for itself (§5.1)
    ResourceFactory factory;
    std::vector<std::uint8_t> small_pixels(4u * 4u * 4u, 0);
    std::vector<std::uint8_t> large_pixels(8u * 8u * 4u, 0);
    const std::shared_ptr<const ImageResource> small = factory.create_image(4, 4, ImageFormat::RGBA8, small_pixels);
    const std::shared_ptr<const ImageResource> large = factory.create_image(8, 8, ImageFormat::RGBA8, large_pixels);
    WindowOptions first_options;
    first_options.title = "albor-wayland-icon-first";
    first_options.size = Size{200.0f, 120.0f};
    first_options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{small});
    WindowOptions second_options;
    second_options.title = "albor-wayland-icon-second";
    second_options.size = Size{200.0f, 120.0f};
    second_options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{large});
    // act
    const std::unique_ptr<WaylandPlatformWindow> first = WaylandPlatformWindow::create(first_options);
    const std::unique_ptr<WaylandPlatformWindow> second = WaylandPlatformWindow::create(second_options);
    // the windows are shown, which maps the toplevel each icon attaches to (§5.1)
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    first->show();
    second->show();
    // the override needs the protocol, because an absent global attaches nothing to either window (§5.1)
    if (!first->icon_protocol_active() || !second->icon_protocol_active()) {
        // assert the absent global attaches nothing to either window, which is the silent degradation (§5.1)
        EXPECT_TRUE(first->icon_buffer_extents().empty());
        EXPECT_TRUE(second->icon_buffer_extents().empty());
        EXPECT_FALSE(first->icon_attached());
        EXPECT_FALSE(second->icon_attached());
        GTEST_SKIP() << "the compositor does not advertise xdg-toplevel-icon-v1, so the per-window icon is not asserted";
    }
    // assert each window carries only its own size, which the per-window option decides (§5.1)
    EXPECT_EQ(first->icon_buffer_extents(), (std::vector<std::size_t>{4u}));
    EXPECT_EQ(second->icon_buffer_extents(), (std::vector<std::size_t>{8u}));
    // assert both icons reached their own toplevel, which an application-wide icon would not do (§5.1)
    EXPECT_TRUE(first->icon_attached());
    EXPECT_TRUE(second->icon_attached());
    first->close();
    second->close();
}

TEST(WaylandPlatform, AWindowWithAnUntranslatableIconLeavesTheCompositorDefault) {
    // arrange a window whose only icon is wide, which the protocol cannot carry as a toplevel icon (§5.1)
    ResourceFactory factory;
    std::vector<std::uint8_t> wide_pixels(4u * 2u * 4u, 0);
    const std::shared_ptr<const ImageResource> wide = factory.create_image(4, 2, ImageFormat::RGBA8, wide_pixels);
    WindowOptions options;
    options.title = "albor-wayland-icon-untranslatable";
    options.size = Size{200.0f, 120.0f};
    options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{wide});
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // the window is shown, which is where the frame path attaches an icon at all (§5.1, §5.3)
    ASSERT_NE(window, nullptr);
    window->show();
    // the empty result only proves a skip where the protocol could have carried a buffer (§5.1)
    if (!window->icon_protocol_active())
        GTEST_SKIP() << "the compositor does not advertise xdg-toplevel-icon-v1, so the skipped size is not asserted";
    // assert no buffer is attached and the connection stays healthy, which a refused buffer would break (§5.1)
    EXPECT_TRUE(window->icon_buffer_extents().empty());
    EXPECT_FALSE(window->icon_attached());
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    EXPECT_EQ(wl_display_get_error(connection->display()), 0);
    window->close();
}

TEST(WaylandPlatform, AWindowWithoutAnIconCarriesNoIconBuffers) {
    // arrange a window that names no icon and inherits none (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-icon-absent";
    options.size = Size{200.0f, 120.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // assert the window attaches nothing, which keeps the compositor's own icon (§5.1)
    ASSERT_NE(window, nullptr);
    window->show();
    EXPECT_TRUE(window->icon_buffer_extents().empty());
    EXPECT_FALSE(window->icon_attached());
    window->close();
}

TEST(WaylandPlatform, AWindowKeepsItsIconAcrossAHideAndShow) {
    // arrange a shown window whose icon the compositor carries (§5.1)
    ResourceFactory factory;
    std::vector<std::uint8_t> small_pixels(4u * 4u * 4u, 0);
    const std::shared_ptr<const ImageResource> small = factory.create_image(4, 4, ImageFormat::RGBA8, small_pixels);
    WindowOptions options;
    options.title = "albor-wayland-icon-remap";
    options.size = Size{200.0f, 120.0f};
    options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{small});
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    // the second show only re-asserts the icon where the protocol carries it (§5.1)
    if (!window->icon_protocol_active()) {
        // assert the absent global attaches nothing, which the remap must not change either (§5.1)
        EXPECT_TRUE(window->icon_buffer_extents().empty());
        EXPECT_FALSE(window->icon_attached());
        GTEST_SKIP() << "the compositor does not advertise xdg-toplevel-icon-v1, so the icon remap is not asserted";
    }
    ASSERT_TRUE(window->icon_attached());
    const std::vector<std::size_t> extents = window->icon_buffer_extents();
    ASSERT_EQ(extents, (std::vector<std::size_t>{4u}));
    // act the window is hidden and shown again, which a mapped surface repeats (§5.3)
    window->hide();
    window->show();
    // assert the role kept the icon it was given, which a released and rebuilt set would lose (§5.1)
    EXPECT_EQ(window->icon_buffer_extents(), extents);
    EXPECT_TRUE(window->icon_attached());
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    EXPECT_EQ(wl_display_get_error(connection->display()), 0);
    window->close();
}

TEST(WaylandPlatform, APopupAttachesNoToplevelIcon) {
    // arrange a shown parent that carries a toplevel icon (§5.1)
    ResourceFactory factory;
    std::vector<std::uint8_t> pixels(4u * 4u * 4u, 0);
    const std::shared_ptr<const ImageResource> image = factory.create_image(4, 4, ImageFormat::RGBA8, pixels);
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-icon-parent";
    parent_options.size = Size{240.0f, 160.0f};
    parent_options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{image});
    const std::unique_ptr<WaylandPlatformWindow> parent = WaylandPlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    // the popup carries an icon of its own, which no toplevel role can display (§5.1)
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-icon-popup";
    popup_options.size = Size{120.0f, 80.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 10.0f, .y = 10.0f, .width = 60.0f, .height = 24.0f};
    popup_options.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{image});
    // act
    const std::unique_ptr<WaylandPlatformWindow> popup = WaylandPlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    popup->show();
    // the popup role is what the assertion needs, which an absent global makes indistinguishable (§5.1)
    if (!parent->icon_protocol_active()) {
        // assert the absent global attaches nothing to either role, which is the silent degradation (§5.1)
        EXPECT_TRUE(popup->icon_buffer_extents().empty());
        EXPECT_FALSE(popup->icon_attached());
        EXPECT_TRUE(parent->icon_buffer_extents().empty());
        EXPECT_FALSE(parent->icon_attached());
        GTEST_SKIP() << "the compositor does not advertise xdg-toplevel-icon-v1, so the popup boundary is not asserted";
    }
    // assert the popup attached nothing while its parent kept its own icon (§5.1)
    EXPECT_TRUE(popup->icon_buffer_extents().empty());
    EXPECT_FALSE(popup->icon_attached());
    EXPECT_EQ(parent->icon_buffer_extents(), (std::vector<std::size_t>{4u}));
    EXPECT_TRUE(parent->icon_attached());
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, ShowsARendererOwnedSurfaceWithoutAPlaceholderBuffer) {
    // arrange a window whose surface a renderer presents through, which owns every commit it makes (§6.3)
    WindowOptions options;
    options.title = "albor-wayland-renderer-owned";
    options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    TestWindowListener listener;
    window->set_listener(&listener);
    auto* native = static_cast<albor::wayland::WaylandNativeSurface*>(const_cast<void*>(window->native_handle().object()));
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    // the renderer claims the surface, which is what the vulkan wsi does when it creates a swapchain (§6.3)
    native->state->renderer_presenting = true;
    // act the window is shown, which maps the surface for the renderer's own next buffer (§5.1)
    window->show();
    // assert the window is on screen and mapped without a platform buffer, which explicit sync refuses (§6.3)
    EXPECT_TRUE(window->visible());
    EXPECT_TRUE(native->state->mapped);
    EXPECT_GT(window->metrics().logical_size.width, 0.0f);
    // act the window is hidden and shown again, which a reopened popup does (§5.1)
    window->hide();
    EXPECT_FALSE(window->visible());
    // assert the unmap spent the map cycle, which the next show starts again (§5.3)
    EXPECT_FALSE(native->state->configured);
    window->show();
    // assert the second show maps it again, because the renderer presents the frame that follows (§6.1)
    EXPECT_TRUE(window->visible());
    EXPECT_TRUE(native->state->mapped);
    // assert the show completed the map cycle, which admits the renderer's next buffer (§5.3)
    EXPECT_TRUE(native->state->configured);
    window->close();
}

TEST(WaylandPlatform, CreatesAPopupAgainstItsParent) {
    // arrange a parent window, which the popup anchors to and follows (§5.1)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-parent";
    parent_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    ASSERT_TRUE(parent->visible());
    // the popup names the parent through the opaque native handle, which the adapter casts back (§5.1)
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-popup";
    popup_options.size = Size{120.0f, 80.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    // act
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    // assert the popup was built against its parent and maps its own surface (§5.1)
    ASSERT_NE(popup, nullptr);
    popup->show();
    EXPECT_TRUE(popup->visible());
    EXPECT_TRUE(popup->native_handle().valid());
    EXPECT_GT(popup->metrics().logical_size.width, 0.0f);
    // assert the popup presents alpha and reserves the cast inset, while the parent owns its pixels (§5.2, §6.2)
    EXPECT_TRUE(popup->metrics().translucent);
    EXPECT_TRUE(popup->popup_presents_alpha());
    EXPECT_FLOAT_EQ(popup->popup_shadow_inset(), POPUP_CONTENT_INSET);
    EXPECT_FALSE(parent->metrics().translucent);
    // act the popup and the parent are closed, which takes both surfaces down (§5.2)
    popup->close();
    parent->close();
    // assert the parent is off screen after its close (§5.2)
    EXPECT_FALSE(parent->visible());
}

TEST(WaylandPlatform, AResizedPopupReopensAtTheLastExtent) {
    // arrange a parent and a shown popup whose card the control resized (§5.1)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-resize-parent";
    parent_options.size = Size{320.0f, 240.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-resize-popup";
    popup_options.size = Size{200.0f, 160.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    popup->show();
    // act
    popup->set_size(Size{140.0f, 100.0f});
    popup->hide();
    popup->show();
    // assert the reopened popup builds its role at the requested extent (§5.1)
    EXPECT_NEAR(popup->metrics().logical_size.width, 140.0f, 1.0f);
    EXPECT_NEAR(popup->metrics().logical_size.height, 100.0f, 1.0f);
    // cleanup both windows leave the compositor (§5.2)
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, AWindowedBlend2DPopupReportsTheAlphaItPresents) {
    // arrange a parent window and a popup, which the cpu renderer presents through its shared memory buffer (§5.2, §6.3)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-blend2d-parent";
    parent_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-blend2d-popup";
    popup_options.size = Size{120.0f, 80.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    popup->show();
    // act the surfaces are built inside a scope, because each one dies before the window it borrows (§5.1)
    {
        albor::blend2d::Blend2DRendererBackend backend;
        const std::unique_ptr<RenderSurface> surface = backend.create_surface(popup->native_handle(), popup->metrics());
        // assert the cpu surface reports the grant the popup buffer carries (§5.2, §6.2)
        ASSERT_NE(surface, nullptr);
        EXPECT_TRUE(surface->translucent());
        // assert the surface adopted the extent the window presents at, which the buffer carries (§6.2)
        EXPECT_FLOAT_EQ(surface->metrics().logical_size.width, popup->metrics().logical_size.width);
        const std::unique_ptr<RenderSurface> parent_surface = backend.create_surface(parent->native_handle(), parent->metrics());
        ASSERT_NE(parent_surface, nullptr);
        // assert an ordinary window reports no alpha (§5.3)
        EXPECT_FALSE(parent_surface->translucent());
    }
    // cleanup both windows leave the compositor after their surfaces are gone (§5.2)
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, APopupReportsItsCardAsTheWindowGeometry) {
    // arrange a parent and a popup whose surface reserves a cast margin on every side (§5.2)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-geometry-parent";
    parent_options.size = Size{320.0f, 240.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    const float inset = POPUP_CONTENT_INSET;
    const Rect anchor_rect = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const Size card{.width = 200.0f, .height = 120.0f};
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-geometry-popup";
    popup_options.size = Size{card.width + inset * 2.0f, card.height + inset * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = inset;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = anchor_rect;
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    const auto* native = dynamic_cast<const WaylandPlatformWindow*>(popup.get());
    ASSERT_NE(native, nullptr);
    // act
    popup->show();
    ASSERT_TRUE(popup->visible());
    // assert the compositor was told the card, not the surface, because the margin is the cast and not the window (§5.2)
    const Size granted = native->popup_configure_size();
    EXPECT_NEAR(granted.width, card.width, 1.0f);
    EXPECT_NEAR(granted.height, card.height, 1.0f);
    // assert the card hangs flush under the trigger, so the margin never shifts the placement (§5.2)
    const Point origin = native->popup_configure_origin();
    EXPECT_NEAR(origin.x, anchor_rect.x, 1.0f);
    EXPECT_NEAR(origin.y, anchor_rect.y + anchor_rect.height, 1.0f);
    // cleanup both windows leave the compositor (§5.2)
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, AReleasedMarginReportsTheWholeSurfaceAsGeometry) {
    // arrange a shown popup whose surface reserved a cast margin and then lost the grant (§5.2)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-release-parent";
    parent_options.size = Size{320.0f, 240.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    const float inset = POPUP_CONTENT_INSET;
    const Size card{.width = 120.0f, .height = 80.0f};
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-release-popup";
    popup_options.size = Size{card.width + inset * 2.0f, card.height + inset * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = inset;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    const auto* native = dynamic_cast<const WaylandPlatformWindow*>(popup.get());
    ASSERT_NE(native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    // assert the card is what the compositor was told before the margin is released (§5.2)
    EXPECT_NEAR(native->popup_configure_size().width, card.width, 1.0f);
    // act the margin is released and the surface reopens, which is the order the stage reconciles in (§5.2)
    popup->hide();
    popup->set_content_inset(0.0f);
    popup->set_size(Size{card.width + inset * 2.0f, card.height + inset * 2.0f});
    popup->show();
    ASSERT_TRUE(popup->visible());
    // assert the whole surface is the card now, so the compositor places all of it (§5.2)
    EXPECT_NEAR(native->popup_configure_size().width, card.width + inset * 2.0f, 1.0f);
    EXPECT_NEAR(native->popup_configure_size().height, card.height + inset * 2.0f, 1.0f);
    // assert the card still hangs flush on the trigger, which the released margin no longer shifts (§5.2)
    EXPECT_NEAR(native->popup_configure_origin().x, 20.0f, 1.0f);
    EXPECT_NEAR(native->popup_configure_origin().y, 44.0f, 1.0f);
    // cleanup both windows leave the compositor (§5.2)
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, AMarginPressOverTheTriggerReachesTheOwnerOnce) {
    // arrange a shown owner and popup whose margin covers the trigger, under listeners on both (§5.2)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-forward-parent";
    parent_options.size = Size{320.0f, 240.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    TestWindowListener parent_listener;
    parent->set_listener(&parent_listener);
    parent->show();
    const Rect anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const float inset = POPUP_CONTENT_INSET;
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-forward-popup";
    popup_options.size = Size{120.0f + inset * 2.0f, 80.0f + inset * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = inset;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = anchor;
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    TestWindowListener listener;
    popup->set_listener(&listener);
    auto* native = dynamic_cast<WaylandPlatformWindow*>(popup.get());
    ASSERT_NE(native, nullptr);
    popup->show();
    ASSERT_TRUE(popup->visible());
    // the press is aimed at the trigger centre, which the popup reports in its own surface space (§5.2)
    const Point origin = native->popup_configure_origin();
    const Point trigger{anchor.x + anchor.width * 0.5f, anchor.y + anchor.height * 0.5f};
    const Point surface_point{trigger.x - origin.x + inset, trigger.y - origin.y + inset};
    // act
    native->deliver_pointer_button_for_test(PointerButton::Left, true, surface_point);
    // assert the owner received the press where the trigger is, and the popup stayed open (§5.2)
    ASSERT_EQ(parent_listener.events, 1U);
    EXPECT_EQ(parent_listener.last_event.kind, EventKind::PointerDown);
    EXPECT_NEAR(parent_listener.last_event.position.x, trigger.x, 1.0f);
    EXPECT_NEAR(parent_listener.last_event.position.y, trigger.y, 1.0f);
    EXPECT_TRUE(popup->visible());
    EXPECT_EQ(listener.closed, 0U);
    // act the release follows, which completes the gesture the owner began (§5.2)
    native->deliver_pointer_button_for_test(PointerButton::Left, false, surface_point);
    // assert the owner saw the release and the popup never routed the pair into its own tree (§5.2)
    EXPECT_EQ(parent_listener.events, 2U);
    EXPECT_EQ(parent_listener.last_event.kind, EventKind::PointerUp);
    EXPECT_EQ(listener.events, 0U);
    // act the secondary and the middle button reach the same owner, which a context menu opens with (§8.3)
    native->deliver_pointer_button_for_test(PointerButton::Right, true, surface_point);
    native->deliver_pointer_button_for_test(PointerButton::Right, false, surface_point);
    native->deliver_pointer_button_for_test(PointerButton::Middle, true, surface_point);
    native->deliver_pointer_button_for_test(PointerButton::Middle, false, surface_point);
    // assert every pair arrived, and the last one carried the middle button (§8.3)
    EXPECT_EQ(parent_listener.events, 6U);
    EXPECT_EQ(parent_listener.last_event.button, PointerButton::Middle);
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, AMarginPressAwayFromTheTriggerDismissesThePopup) {
    // arrange a shown popup whose margin the press reaches away from the trigger (§5.2)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-margin-parent";
    parent_options.size = Size{320.0f, 240.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-margin-popup";
    popup_options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    TestWindowListener listener;
    popup->set_listener(&listener);
    auto* native = dynamic_cast<WaylandPlatformWindow*>(popup.get());
    ASSERT_NE(native, nullptr);
    popup->show();
    // act a press lands in the margin above the card, which is no control at all (§5.2)
    native->deliver_pointer_button_for_test(PointerButton::Left, true, Point{2.0f, 2.0f});
    // assert the popup left the screen and its control was told once (§5.2)
    EXPECT_FALSE(popup->visible());
    EXPECT_EQ(listener.closed, 1U);
    parent->close();
}

TEST(WaylandPlatform, APressOnTheCardStaysWithThePopup) {
    // arrange a shown popup whose card owns the press, under a listener (§5.2)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-card-parent";
    parent_options.size = Size{320.0f, 240.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    TestWindowListener parent_listener;
    parent->set_listener(&parent_listener);
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-card-popup";
    popup_options.size = Size{120.0f + POPUP_CONTENT_INSET * 2.0f, 80.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    TestWindowListener listener;
    popup->set_listener(&listener);
    auto* native = dynamic_cast<WaylandPlatformWindow*>(popup.get());
    ASSERT_NE(native, nullptr);
    popup->show();
    // act a press lands on the card, which is the popup's own content (§5.2)
    native->deliver_pointer_button_for_test(PointerButton::Left, true, Point{POPUP_CONTENT_INSET + 5.0f, POPUP_CONTENT_INSET + 5.0f});
    // assert the popup kept the press and stayed open, because the card is not the margin (§5.2)
    EXPECT_EQ(listener.events, 1U);
    EXPECT_EQ(listener.last_event.kind, EventKind::PointerDown);
    EXPECT_TRUE(popup->visible());
    EXPECT_EQ(parent_listener.events, 0U);
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, ADismissedPopupReportsItsDismissalOnce) {
    // arrange a shown popup under a listener, which the framework may dismiss without a press (§5.1)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-dismiss-parent";
    parent_options.size = Size{320.0f, 240.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    parent->show();
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-dismiss-popup";
    popup_options.size = Size{120.0f, 80.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    TestWindowListener listener;
    popup->set_listener(&listener);
    popup->show();
    // act the framework dismisses it, which is what an outside press asks the platform for (§5.2)
    popup->dismiss_popup();
    // assert the popup left the screen and its control was told once (§5.1)
    EXPECT_FALSE(popup->visible());
    EXPECT_EQ(listener.closed, 1U);
    // act a second dismissal
    popup->dismiss_popup();
    // assert an already dismissed popup reports nothing twice, because the control already closed (§5.1)
    EXPECT_EQ(listener.closed, 1U);
    parent->close();
}

TEST(WaylandPlatform, MetricsFollowTheCompositorScale) {
    // arrange a shown window on the compositor the suite runs against, which may carry a scale (§5.3, AD-27)
    WindowOptions options;
    options.title = "albor-wayland-scale";
    options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    ASSERT_TRUE(window->visible());
    // act
    const WindowMetrics metrics = window->metrics();
    // assert the physical extent is the logical extent at the reported scale (AD-27)
    ASSERT_TRUE(metrics.valid());
    EXPECT_GT(metrics.scale_factor, 0.0f);
    EXPECT_FLOAT_EQ(metrics.pixel_size.width, metrics.logical_size.width * metrics.scale_factor);
    EXPECT_FLOAT_EQ(metrics.pixel_size.height, metrics.logical_size.height * metrics.scale_factor);
    // a run the compositor scaled expects the exact factor, which the headless runner passes in (§5.3)
    if (const std::optional<std::string> expected = albor::core::get_environment_variable("ALBOR_EXPECT_SCALE"); expected.has_value())
        EXPECT_FLOAT_EQ(metrics.scale_factor, std::stof(*expected));
    window->close();
}

TEST(WaylandPlatform, FractionalScaleMapsPreferredScaleToMetrics) {
    // act, assert one hundred twenty is the identity, which the protocol names as one logical pixel (AD-27)
    EXPECT_FLOAT_EQ(fractional_scale_factor(120), 1.0f);
    // act, assert a 1.25 desktop arrives as one hundred fifty, which the metric reports (AD-27)
    EXPECT_FLOAT_EQ(fractional_scale_factor(150), 1.25f);
    // act, assert a 1.5 desktop arrives as one hundred eighty, which the metric reports (AD-27)
    EXPECT_FLOAT_EQ(fractional_scale_factor(180), 1.5f);
    // act, assert a compositor that names no scale falls back to the identity (AD-27)
    EXPECT_FLOAT_EQ(fractional_scale_factor(0), 1.0f);
    // act, assert the physical extent at 1.5 is the logical extent times the factor (AD-27)
    const WindowMetrics at_1_5 = WindowMetrics::from_logical(Size{240.0f, 160.0f}, 1.5f);
    EXPECT_FLOAT_EQ(at_1_5.scale_factor, 1.5f);
    EXPECT_FLOAT_EQ(at_1_5.pixel_size.width, 360.0f);
    EXPECT_FLOAT_EQ(at_1_5.pixel_size.height, 240.0f);
    // act, assert the physical extent at 1.25 follows the same mapping (AD-27)
    const WindowMetrics at_1_25 = WindowMetrics::from_logical(Size{320.0f, 200.0f}, 1.25f);
    EXPECT_FLOAT_EQ(at_1_25.pixel_size.width, 400.0f);
    EXPECT_FLOAT_EQ(at_1_25.pixel_size.height, 250.0f);
    // act, assert the viewport destination is the logical extent the buffer is scaled onto (AD-27)
    EXPECT_EQ(viewport_destination(Size{240.0f, 160.0f}), (Size{240.0f, 160.0f}));
    // act, assert the destination rounds halfway away from zero, which the toplevel rule names (AD-27)
    EXPECT_EQ(viewport_destination(Size{240.5f, 160.5f}), (Size{241.0f, 161.0f}));
}

TEST(WaylandPlatform, FractionalScaleFallsBackWithoutBothProtocols) {
    // act, assert only the pair of protocols enables the fractional mapping (AD-27)
    EXPECT_TRUE(fractional_scale_available(true, true));
    // act, assert a compositor without the viewporter keeps the integer scale (AD-27)
    EXPECT_FALSE(fractional_scale_available(true, false));
    // act, assert a compositor without the manager keeps the integer scale (AD-27)
    EXPECT_FALSE(fractional_scale_available(false, true));
    // act, assert a compositor with neither keeps the integer scale (AD-27)
    EXPECT_FALSE(fractional_scale_available(false, false));
    // arrange a shown window on whichever compositor the suite runs against (AD-27)
    WindowOptions options;
    options.title = "albor-wayland-fractional-fallback";
    options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    ASSERT_TRUE(window->visible());
    const auto* wayland = dynamic_cast<const WaylandPlatformWindow*>(window.get());
    ASSERT_NE(wayland, nullptr);
    // act
    const WindowMetrics metrics = window->metrics();
    // assert a compositor without the protocols reports an integral factor, which the fallback path applies (AD-27)
    if (!wayland->fractional_scale_active())
        EXPECT_FLOAT_EQ(metrics.scale_factor, static_cast<float>(static_cast<int>(metrics.scale_factor)));
    // assert the physical extent follows the reported factor on either path (AD-27)
    EXPECT_FLOAT_EQ(metrics.pixel_size.width, metrics.logical_size.width * metrics.scale_factor);
    EXPECT_FLOAT_EQ(metrics.pixel_size.height, metrics.logical_size.height * metrics.scale_factor);
    window->close();
}

TEST(WaylandPlatform, FractionalScaleReportsThePhysicalExtent) {
    // arrange a shown window, which a compositor with both protocols reports the preference on (AD-27)
    WindowOptions options;
    options.title = "albor-wayland-fractional";
    options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    ASSERT_TRUE(window->visible());
    const auto* wayland = dynamic_cast<const WaylandPlatformWindow*>(window.get());
    ASSERT_NE(wayland, nullptr);
    // a compositor without both protocols cannot express the preference, which the fallback test covers (AD-27)
    if (!wayland->fractional_scale_active())
        GTEST_SKIP() << "the compositor does not advertise fractional scale, so the fractional path is not exercised";
    // act
    const WindowMetrics metrics = window->metrics();
    // assert the factor is a whole number of one hundred twentieths, which the protocol carries (AD-27)
    EXPECT_NEAR(metrics.scale_factor * 120.0f, std::round(metrics.scale_factor * 120.0f), 0.001f);
    // assert the physical extent is the logical extent at the reported factor (AD-27)
    EXPECT_FLOAT_EQ(metrics.pixel_size.width, metrics.logical_size.width * metrics.scale_factor);
    EXPECT_FLOAT_EQ(metrics.pixel_size.height, metrics.logical_size.height * metrics.scale_factor);
    // a run that names the expected factor asserts it exactly, which the 1.25 and 1.5 runners pass in (AD-27)
    if (const std::optional<std::string> expected = albor::core::get_environment_variable("ALBOR_EXPECT_SCALE"); expected.has_value())
        EXPECT_FLOAT_EQ(metrics.scale_factor, std::stof(*expected));
    window->close();
}

TEST(WaylandPlatform, ActivationIsReachableAndReleasesItsToken) {
    // arrange a shown window, which the compositor may raise through xdg activation (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-activation";
    options.size = Size{200.0f, 120.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    window->show();
    ASSERT_TRUE(window->visible());
    // act the window is activated twice, which a superseded token must survive (§5.1)
    window->activate();
    window->activate();
    // assert the window stayed on screen, which the no-op fallback and the granted path share (§5.1)
    EXPECT_TRUE(window->visible());
    // act the window closes with a token possibly unanswered, which the teardown releases (§5.1)
    window->close();
    // assert the close left the window off screen (§5.2)
    EXPECT_FALSE(window->visible());
}

TEST(WaylandPlatform, PrefersNativeDecorationsOverLibdecor) {
    // act, assert the compositor chrome wins whenever xdg-decoration is advertised (§5.3)
    EXPECT_EQ(choose_decoration(true, true), WaylandDecorationMode::ServerSide);
    EXPECT_EQ(choose_decoration(true, false), WaylandDecorationMode::ServerSide);
    // act, assert libdecor is the fallback where the compositor has no xdg-decoration (§5.3)
    EXPECT_EQ(choose_decoration(false, true), WaylandDecorationMode::ClientSide);
    // act, assert a host with neither still opens the window, without chrome (§5.3)
    EXPECT_EQ(choose_decoration(false, false), WaylandDecorationMode::None);
}

TEST(WaylandPlatform, SelectsADecorationForAWindow) {
    // arrange a shown window on the headless compositor, which uses one of the two decoration paths (§5.3)
    WindowOptions options;
    options.title = "albor-wayland-decoration";
    options.size = Size{200.0f, 120.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    // act the platform window reports the decoration it selected (§5.3)
    const auto* wayland = dynamic_cast<const WaylandPlatformWindow*>(window.get());
    ASSERT_NE(wayland, nullptr);
    // assert the selected decoration and the chrome that carries it agree (§5.3)
    const WaylandDecorationMode mode = wayland->decoration_mode();
    if (mode == WaylandDecorationMode::ClientSide)
        EXPECT_TRUE(wayland->uses_client_side_frame());
    else
        EXPECT_FALSE(wayland->uses_client_side_frame());
    window->close();
}

TEST(WaylandPlatform, AFixedWindowPinsItsContentExtent) {
    // arrange a fixed window on the compositor the suite runs against (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-fixed";
    options.size = Size{240.0f, 160.0f};
    options.resizable = false;
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    // the libdecor path pins through the frame, which a server-side compositor does not exercise (§5.3)
    if (window->uses_client_side_frame())
        GTEST_SKIP() << "the compositor uses client-side decorations, so the xdg size hints are not applied";
    EXPECT_FLOAT_EQ(window->fixed_content_size().width, 240.0f);
    EXPECT_FLOAT_EQ(window->fixed_content_size().height, 160.0f);
    // act
    window->set_size(Size{300.0f, 200.0f});
    // assert the pinned extent follows, which keeps a programmatic resize allowed (§5.1)
    EXPECT_FLOAT_EQ(window->fixed_content_size().width, 300.0f);
    EXPECT_FLOAT_EQ(window->fixed_content_size().height, 200.0f);
    window->close();
}

TEST(WaylandPlatform, AResizableWindowPinsNoContentExtent) {
    // arrange a resizable window, which leaves the extent to the user and the compositor (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-resizable";
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    EXPECT_FLOAT_EQ(window->fixed_content_size().width, 0.0f);
    EXPECT_FLOAT_EQ(window->fixed_content_size().height, 0.0f);
    window->close();
}

TEST(WaylandPlatform, AWindowReportsWhetherItsClientSideFrameCarriesEachAction) {
    // arrange a normal window, which carries a client-side frame only where the compositor leaves the chrome (§5.3)
    WindowOptions options;
    options.title = "albor-wayland-frame-actions";
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create(options);
    // assert
    ASSERT_NE(window, nullptr);
    const bool client_side = window->uses_client_side_frame();
    EXPECT_EQ(window->frame_resizable(), client_side);
    EXPECT_EQ(window->frame_minimizable(), client_side);
    EXPECT_EQ(window->frame_maximizable(), client_side);
    EXPECT_EQ(window->frame_moveable(), client_side);
    EXPECT_EQ(window->frame_closeable(), client_side);
    window->close();
}

TEST(WaylandPlatform, AClientSideFrameNamesItsClientSideParent) {
    // arrange a parent whose frame the fallback draws (§5.1)
    WindowOptions parent_options;
    parent_options.title = "albor-csd-parent";
    parent_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<WaylandPlatformWindow> parent = WaylandPlatformWindow::create_with_client_side_frame(parent_options);
    if (parent == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    // arrange a child that names the parent frame (§5.1)
    WindowOptions child_options;
    child_options.title = "albor-csd-child";
    child_options.role = WindowRole::Dialog;
    child_options.size = Size{200.0f, 120.0f};
    child_options.native_parent = parent->native_window_handle();
    // act
    const std::unique_ptr<WaylandPlatformWindow> child = WaylandPlatformWindow::create_with_client_side_frame(child_options);
    // assert
    ASSERT_NE(child, nullptr);
    EXPECT_TRUE(child->uses_client_side_frame());
    child->close();
    parent->close();
}

TEST(WaylandPlatform, AFixedClientSideFrameDropsResizeAndMinimize) {
    // arrange a fixed dialog whose chrome the compositor leaves to libdecor (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-fixed-frame";
    options.role = WindowRole::Dialog;
    options.size = Size{240.0f, 160.0f};
    options.resizable = false;
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_FALSE(window->frame_resizable());
    EXPECT_FALSE(window->frame_minimizable());
    EXPECT_FALSE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    // act
    window->set_size(Size{300.0f, 200.0f});
    // assert the pinned extent follows, which libdecor applies on its next commit (§5.1)
    EXPECT_FLOAT_EQ(window->fixed_content_size().width, 300.0f);
    EXPECT_FLOAT_EQ(window->fixed_content_size().height, 200.0f);
    window->close();
}

TEST(WaylandPlatform, ADefaultClientSideDialogOffersOnlyClose) {
    // arrange a default dialog whose chrome the compositor leaves to libdecor (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-default-frame";
    options.role = WindowRole::Dialog;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_FALSE(window->frame_resizable());
    EXPECT_FALSE(window->frame_minimizable());
    EXPECT_FALSE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    // the fixed default pins the extent, which a dialog without resize carries (§5.1)
    EXPECT_FLOAT_EQ(window->fixed_content_size().width, 240.0f);
    EXPECT_FLOAT_EQ(window->fixed_content_size().height, 160.0f);
    window->close();
}

TEST(WaylandPlatform, AResizableClientSideDialogOffersResizeWithoutMinimizeOrMaximize) {
    // arrange a resizable dialog whose chrome the compositor leaves to libdecor (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-resizable-frame";
    options.role = WindowRole::Dialog;
    options.resizable = true;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_TRUE(window->frame_resizable());
    EXPECT_FALSE(window->frame_minimizable());
    EXPECT_FALSE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, AResizableMaximizableClientSideDialogOffersMaximize) {
    // arrange a dialog that explicitly keeps maximize with resize (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-maximizable-frame";
    options.role = WindowRole::Dialog;
    options.resizable = true;
    options.maximizable = true;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_TRUE(window->frame_resizable());
    EXPECT_FALSE(window->frame_minimizable());
    EXPECT_TRUE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, ADefaultClientSideNormalFrameOffersEveryAction) {
    // arrange a default normal window, whose role carries the standard frame (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-normal-frame";
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_TRUE(window->frame_resizable());
    EXPECT_TRUE(window->frame_minimizable());
    EXPECT_TRUE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, AClientSideNormalFrameDropsTheActionsItsChromeRemoves) {
    // arrange a normal window that keeps resize but drops the other frame actions (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-reduced-frame";
    options.minimizable = false;
    options.maximizable = false;
    options.closable = false;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_TRUE(window->frame_resizable());
    EXPECT_FALSE(window->frame_minimizable());
    EXPECT_FALSE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_FALSE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, AClientSideNormalFrameCanDropOnlyMinimize) {
    // arrange a normal window that keeps every frame action except minimize (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-no-minimize-frame";
    options.minimizable = false;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_TRUE(window->frame_resizable());
    EXPECT_FALSE(window->frame_minimizable());
    EXPECT_TRUE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, AClientSideNormalFrameCanDropOnlyMaximize) {
    // arrange a normal window that keeps every frame action except maximize (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-no-maximize-frame";
    options.maximizable = false;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_TRUE(window->frame_resizable());
    EXPECT_TRUE(window->frame_minimizable());
    EXPECT_FALSE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, AFixedClientSideNormalFrameResolvesMinimizeAndMaximizeOff) {
    // arrange a fixed normal window, whose dependent flags resolve off (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-fixed-normal-frame";
    options.resizable = false;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_FALSE(window->frame_resizable());
    EXPECT_FALSE(window->frame_minimizable());
    EXPECT_FALSE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, AFixedClientSideFrameKeepsAnExplicitMinimize) {
    // arrange a fixed frame that explicitly asks for minimize (§5.1)
    WindowOptions options;
    options.title = "albor-wayland-fixed-minimizable-frame";
    options.resizable = false;
    options.minimizable = true;
    options.size = Size{240.0f, 160.0f};
    // act
    const std::unique_ptr<WaylandPlatformWindow> window = WaylandPlatformWindow::create_with_client_side_frame(options);
    // assert
    if (window == nullptr)
        GTEST_SKIP() << "libdecor is not built on this host";
    ASSERT_TRUE(window->uses_client_side_frame());
    EXPECT_FALSE(window->frame_resizable());
    EXPECT_TRUE(window->frame_minimizable());
    EXPECT_FALSE(window->frame_maximizable());
    EXPECT_TRUE(window->frame_moveable());
    EXPECT_TRUE(window->frame_closeable());
    window->close();
}

TEST(WaylandPlatform, CreatesAPopupUnderAClientSideDecoratedWindow) {
    // arrange a parent window whose decoration the compositor answers (§5.3)
    WindowOptions parent_options;
    parent_options.title = "albor-wayland-decorated-parent";
    parent_options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> parent = PlatformWindow::create(parent_options);
    ASSERT_NE(parent, nullptr);
    const auto* wayland_parent = dynamic_cast<const WaylandPlatformWindow*>(parent.get());
    ASSERT_NE(wayland_parent, nullptr);
    // the frame path needs a compositor without server-side chrome, which headless weston does not provide (§5.3)
    if (wayland_parent->decoration_mode() != WaylandDecorationMode::ClientSide)
        GTEST_SKIP() << "the compositor draws server-side decorations, so the libdecor parent path is not exercised";
    parent->show();
    ASSERT_TRUE(parent->visible());
    // arrange a popup parented to the decorated window, which needs the frame-owned shell surface (§5.1)
    WindowOptions popup_options;
    popup_options.title = "albor-wayland-decorated-popup";
    popup_options.size = Size{120.0f, 80.0f};
    popup_options.role = WindowRole::Popup;
    popup_options.native_parent = parent->native_window_handle();
    popup_options.anchor = Rect{.x = 20.0f, .y = 20.0f, .width = 80.0f, .height = 24.0f};
    // act
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    // assert the parent's frame-owned role accepted the popup (§5.1, §5.3)
    ASSERT_NE(popup, nullptr);
    popup->show();
    EXPECT_TRUE(popup->visible());
    popup->close();
    parent->close();
}

TEST(WaylandPlatform, ShowsAClientSideDecoratedWindowAgainAfterAHide) {
    // arrange a window whose decoration the compositor leaves to libdecor (§5.3)
    WindowOptions options;
    options.title = "albor-wayland-decorated-remap";
    options.size = Size{240.0f, 160.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    ASSERT_NE(window, nullptr);
    const auto* wayland_window = dynamic_cast<const WaylandPlatformWindow*>(window.get());
    ASSERT_NE(wayland_window, nullptr);
    // the frame path needs a compositor without server-side chrome, which headless weston does not provide (§5.3)
    if (!wayland_window->uses_client_side_frame())
        GTEST_SKIP() << "the compositor draws server-side decorations, so the libdecor remap is not exercised";
    auto* native = static_cast<wayland::WaylandNativeSurface*>(const_cast<void*>(window->native_handle().object()));
    ASSERT_NE(native, nullptr);
    ASSERT_NE(native->state, nullptr);
    // act the window is shown, hidden and shown again, which a frame-owned surface repeats the same way (§5.3)
    window->show();
    ASSERT_TRUE(window->visible());
    window->hide();
    EXPECT_FALSE(window->visible());
    window->show();
    // assert the frame handshake completed without a protocol error, which a buffer before the configure would raise (§5.3)
    EXPECT_TRUE(window->visible());
    EXPECT_TRUE(native->state->mapped);
    EXPECT_TRUE(native->state->configured);
    EXPECT_EQ(wl_display_get_error(native->state->display), 0);
    window->close();
}

TEST(WaylandPlatform, MapsXkbKeysAndModifiers) {
    // act, assert the named keys and the modifier set map onto the portable names (§8.3)
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_SPACE), Key::Space);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_RETURN), Key::Return);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_KEYPAD_ENTER), Key::Return);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_ESCAPE), Key::Escape);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_MENU), Key::Menu);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_LEFT), Key::ArrowLeft);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_F1), Key::F1);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_A_LOWER), Key::A);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_Z_UPPER), Key::Z);
    EXPECT_EQ(linux_platform::key_from_keysym(linux_platform::KEYSYM_ZERO), Key::Zero);
    // act, assert the modifier set maps onto the portable flags (§8.3)
    const Modifiers modifiers = linux_platform::modifiers_from_state(true, false, true, false);
    EXPECT_TRUE(modifiers.shift);
    EXPECT_FALSE(modifiers.control);
    EXPECT_TRUE(modifiers.option);
    EXPECT_FALSE(modifiers.command);
}

TEST(WaylandPlatform, AKeyCommitsTheTextItTypes) {
    // arrange the modifier sets a plain press and an accelerator chord carry (§8.3)
    const Modifiers plain = linux_platform::modifiers_from_state(false, false, false, false);
    const Modifiers chorded = linux_platform::modifiers_from_state(false, true, false, false);
    // act, assert a printable character commits the utf8 the keymap produced (§8.3)
    EXPECT_EQ(linux_platform::text_from_key(plain, "A", 1), "A");
    EXPECT_EQ(linux_platform::text_from_key(plain, " ", 1), " ");
    EXPECT_EQ(linux_platform::text_from_key(plain, "\xc3\xa9", 2), "\xc3\xa9");
    // act, assert a named key and an accelerator chord commit no text (§8.3)
    EXPECT_TRUE(linux_platform::text_from_key(plain, "\r", 1).empty());
    EXPECT_TRUE(linux_platform::text_from_key(plain, "\t", 1).empty());
    EXPECT_TRUE(linux_platform::text_from_key(plain, "\b", 1).empty());
    EXPECT_TRUE(linux_platform::text_from_key(plain, "\x7f", 1).empty());
    EXPECT_TRUE(linux_platform::text_from_key(chorded, "c", 1).empty());
    EXPECT_TRUE(linux_platform::text_from_key(plain, nullptr, 0).empty());
}

TEST(WaylandPlatform, TheEventLoopPacesFrames) {
    // arrange a loop over the headless compositor, whose pacing timer raises the first tick (§4.3)
    wayland::WaylandEventLoop loop;
    EXPECT_GT(loop.refresh_hz(), 0.0);
    std::atomic<bool> pumped{false};
    loop.set_pump_handler([&pumped, &loop] {
        pumped = true;
        loop.quit();
    });
    // act the loop runs on its own thread until the first pump stops it (§4.3)
    loop.start_frame_pacing();
    std::thread runner([&loop] { loop.run(); });
    runner.join();
    // assert the pacing source delivered a frame, which is what the loop exists for (§4.3)
    EXPECT_TRUE(pumped.load());
}

TEST(WaylandPlatform, InstallsTheClipboard) {
    // act the platform auto install registers the data device clipboard (§3.5)
    Clipboard* clipboard = process_clipboard();
    // assert the clipboard is reachable and carries no text before a copy (§3.5)
    ASSERT_NE(clipboard, nullptr);
    EXPECT_TRUE(clipboard->text().empty());
    EXPECT_FALSE(clipboard->has_text());
    // arrange the seat the desktop offers, which a headless compositor leaves absent (§3.5)
    const std::shared_ptr<wayland::WaylandConnection> connection = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(connection, nullptr);
    // assert readiness follows the seat and the data device manager, which a desktop session carries (§3.5)
    const bool device_present = connection->seat() != nullptr && connection->data_devices() != nullptr;
    EXPECT_EQ(clipboard->ready(), device_present);
}

TEST(WaylandPlatform, ReplacesAPoisonedConnectionOnTheNextConnect) {
    // arrange the shared display whose cache the next window would reuse (§5.3)
    const std::shared_ptr<wayland::WaylandConnection> poisoned = wayland::WaylandConnection::connect(std::string_view());
    ASSERT_NE(poisoned, nullptr);
    ASSERT_TRUE(poisoned->valid());
    // arrange a window that predates the fault, which keeps the dead display alive through its connection (§5.3)
    WindowOptions survivor_options;
    survivor_options.title = "albor-wayland-before-protocol-error";
    survivor_options.size = Size{64.0f, 48.0f};
    const std::unique_ptr<PlatformWindow> survivor = PlatformWindow::create(survivor_options);
    ASSERT_NE(survivor, nullptr);
    survivor->show();
    ASSERT_TRUE(survivor->visible());
    // arrange a surface on that display, which carries the request the fault rides (§5.3)
    wl_surface* surface = wl_compositor_create_surface(poisoned->compositor());
    ASSERT_NE(surface, nullptr);
    // act a zero buffer scale is a fatal protocol error, which both compositors report (§5.3)
    wl_surface_set_buffer_scale(surface, 0);
    EXPECT_LT(wl_display_roundtrip(poisoned->display()), 0);
    // assert the display reports the fatal error, which no later window can present through (§5.3)
    EXPECT_FALSE(poisoned->valid());
    // act a window asks for the connection the dead display is cached under (§5.3)
    const std::shared_ptr<wayland::WaylandConnection> replacement = wayland::WaylandConnection::connect(std::string_view());
    // assert the cache handed out a different live display, which the next window presents through (§5.3)
    ASSERT_NE(replacement, nullptr);
    EXPECT_NE(replacement->display(), poisoned->display());
    EXPECT_TRUE(replacement->valid());
    // act a window is created after the fatal error, which the poisoned cache would have refused (§5.3)
    WindowOptions options;
    options.title = "albor-wayland-after-protocol-error";
    options.size = Size{64.0f, 48.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // assert the window came up on the replacement display, which the poison never reaches (§5.3)
    ASSERT_NE(window, nullptr);
    window->show();
    EXPECT_TRUE(window->visible());
    window->close();
    // act the window that predates the fault is closed, which releases its proxies on the dead display (§5.3)
    survivor->close();
    // assert the close completed, which the replacement display never sees (§5.3)
    EXPECT_FALSE(survivor->visible());
    // the faulted surface is released locally, which the dead display answers no request for (§5.3)
    wl_surface_destroy(surface);
}
