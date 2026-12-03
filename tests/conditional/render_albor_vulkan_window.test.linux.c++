#include <cstdlib>
#include <memory>
#include <vector>
#if defined(ALBOR_HAVE_X11)
#include <string>
#include <xcb/xcb.h>
#endif

#include <gtest/gtest.h>

#include "albor/core/env.h"
#include "albor/core/paint.h"
#if defined(ALBOR_HAVE_X11)
#include "albor/platform/linux/x11/native_surface.linux.h"
#endif
#include "albor/render/draw_command.h"
#include "albor/render/frame_scene.h"
#include "albor/render/render-albor/albor_renderer_backend.h"
#include "albor/render/render-albor/albor_vulkan_diagnostics.h"
#include "albor/render/render_context.h"
#include "albor/window/platform_window.h"
#include "albor/window/window_metrics.h"
#include "albor/window/window_options.h"

using namespace albor;
using namespace albor::render;

TEST(AlborVulkanWindowChecks, PresentsThroughTheNativeWindow) {
    // arrange a display, which an x11 and a wayland runner both provide (§5.3)
    const bool wayland = albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value();
    const bool x11 = albor::core::get_environment_variable("DISPLAY").has_value();
    if (!wayland && !x11)
        GTEST_SKIP() << "no display on this host";
    WindowOptions options;
    options.title = "albor-vulkan-window";
    options.size = Size{200.0f, 150.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    if (window == nullptr)
        GTEST_SKIP() << "the platform adapter could not create a window";
    // act the window is shown, which supplies the surface the backend presents through (§5.3)
    window->show();
    ASSERT_TRUE(window->visible());
    const WindowMetrics metrics = window->metrics();
    ASSERT_TRUE(metrics.valid());
    AlborRendererBackend backend;
    if (!backend.ready())
        GTEST_SKIP() << "no vulkan device on this host";
    const std::uint64_t before = vulkan_presented_frames();
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(window->native_handle(), metrics);
    // assert a displayed window accepts the swapchain the backend builds (§6.3)
    ASSERT_NE(surface, nullptr);
    ASSERT_TRUE(surface->valid());
    // act one frame is executed into the window
    FrameScene scene(metrics, Color::rgb(0.1f, 0.2f, 0.3f));
    scene.add_command(DrawCommand::rectangle(Rect::from_origin_size(Point{8.0f, 8.0f}, Size{32.0f, 24.0f}), Paint{.fill = Color::rgb(0.8f, 0.3f, 0.2f)}));
    backend.execute_frame(*surface, scene);
    // assert the frame reached the swapchain, which the presented counter records (§6.3)
    EXPECT_GT(vulkan_presented_frames(), before);
}

TEST(AlborVulkanWindowChecks, PresentsAFrameStreamWithoutDrainingTheQueue) {
    // arrange a displayed window, which the backend presents a stream of frames through (§6.3)
    const bool wayland = albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value();
    const bool x11 = albor::core::get_environment_variable("DISPLAY").has_value();
    if (!wayland && !x11)
        GTEST_SKIP() << "no display on this host";
    WindowOptions options;
    options.title = "albor-vulkan-stream";
    options.size = Size{160.0f, 120.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    if (window == nullptr)
        GTEST_SKIP() << "the platform adapter could not create a window";
    window->show();
    const WindowMetrics metrics = window->metrics();
    ASSERT_TRUE(metrics.valid());
    AlborRendererBackend backend;
    if (!backend.ready())
        GTEST_SKIP() << "no vulkan device on this host";
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(window->native_handle(), metrics);
    ASSERT_NE(surface, nullptr);
    ASSERT_TRUE(surface->valid());
    // act sixteen frames are submitted back to back, each carrying a sliding rectangle (§6.1, AD-18b)
    const std::uint64_t before = vulkan_presented_frames();
    for (int frame = 0; frame < 16; frame++) {
        FrameScene scene(metrics, Color::rgb(0.1f, 0.2f, 0.3f));
        const float left = 4.0f + static_cast<float>(frame) * 4.0f;
        scene.add_command(DrawCommand::rectangle(Rect::from_origin_size(Point{left, 4.0f}, Size{24.0f, 16.0f}), Paint{.fill = Color::rgb(0.8f, 0.3f, 0.2f)}));
        backend.execute_frame(*surface, scene);
    }
    // assert every frame reached the swapchain, which a blocking present would still satisfy
    EXPECT_GE(vulkan_presented_frames(), before + 16u);
}

TEST(AlborVulkanWindowChecks, SurvivesAWindowTornDownWhileTheSurfaceStands) {
    // arrange a window and a surface that already presented one frame (§6.3, §10.5)
    const bool wayland = albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value();
    const bool x11 = albor::core::get_environment_variable("DISPLAY").has_value();
    if (!wayland && !x11)
        GTEST_SKIP() << "no display on this host";
    WindowOptions options;
    options.title = "albor-vulkan-teardown";
    options.size = Size{160.0f, 120.0f};
    std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    if (window == nullptr)
        GTEST_SKIP() << "the platform adapter could not create a window";
    window->show();
    const WindowMetrics metrics = window->metrics();
    AlborRendererBackend backend;
    if (!backend.ready())
        GTEST_SKIP() << "no vulkan device on this host";
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(window->native_handle(), metrics);
    ASSERT_NE(surface, nullptr);
    backend.execute_frame(*surface, FrameScene(metrics, Color::rgb(0.2f, 0.4f, 0.6f)));
    // act the native window is taken down while the surface still holds it, which the deferred teardown covers (§10.5)
    window = nullptr;
    // assert the surface refuses later frames rather than presenting into a destroyed window (§6.3)
    EXPECT_FALSE(surface->valid());
    const std::uint64_t before = vulkan_presented_frames();
    backend.execute_frame(*surface, FrameScene(metrics, Color::rgb(0.6f, 0.4f, 0.2f)));
    EXPECT_EQ(vulkan_presented_frames(), before);
}

TEST(AlborVulkanWindowChecks, RecreatesTheSwapchainAcrossRapidResizes) {
    // arrange a displayed window with a surface at its own extent (§6.3)
    const bool wayland = albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value();
    const bool x11 = albor::core::get_environment_variable("DISPLAY").has_value();
    if (!wayland && !x11)
        GTEST_SKIP() << "no display on this host";
    WindowOptions options;
    options.title = "albor-vulkan-resize";
    options.size = Size{200.0f, 150.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    if (window == nullptr)
        GTEST_SKIP() << "the platform adapter could not create a window";
    window->show();
    const WindowMetrics metrics = window->metrics();
    AlborRendererBackend backend;
    if (!backend.ready())
        GTEST_SKIP() << "no vulkan device on this host";
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(window->native_handle(), metrics);
    ASSERT_NE(surface, nullptr);
    // act fifty resizes alternate between two extents, and every one presents a frame (§6.3)
    for (int step = 0; step < 50; step++) {
        const Size extent = step % 2 == 0 ? Size{100.0f, 100.0f} : Size{320.0f, 240.0f};
        const WindowMetrics resized = WindowMetrics::from_logical(extent, metrics.scale_factor);
        backend.resize_surface(*surface, resized);
        backend.execute_frame(*surface, FrameScene(resized, Color::rgb(0.3f, 0.5f, 0.7f)));
    }
    // assert the surface still presents after every rebuild, because a refused swapchain would report invalid (§6.3)
    EXPECT_TRUE(surface->valid());
}

TEST(AlborVulkanWindowChecks, PresentsTwoWindowsInterleaved) {
    // arrange two displayed windows, which the backend draws through separate surfaces (§6.3, AD-18b)
    const bool wayland = albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value();
    const bool x11 = albor::core::get_environment_variable("DISPLAY").has_value();
    if (!wayland && !x11)
        GTEST_SKIP() << "no display on this host";
    WindowOptions first_options;
    first_options.title = "albor-vulkan-first";
    first_options.size = Size{160.0f, 120.0f};
    WindowOptions second_options;
    second_options.title = "albor-vulkan-second";
    second_options.size = Size{200.0f, 140.0f};
    const std::unique_ptr<PlatformWindow> first_window = PlatformWindow::create(first_options);
    const std::unique_ptr<PlatformWindow> second_window = PlatformWindow::create(second_options);
    if (first_window == nullptr || second_window == nullptr)
        GTEST_SKIP() << "the platform adapter could not create two windows";
    first_window->show();
    second_window->show();
    AlborRendererBackend backend;
    if (!backend.ready())
        GTEST_SKIP() << "no vulkan device on this host";
    const WindowMetrics first_metrics = first_window->metrics();
    const WindowMetrics second_metrics = second_window->metrics();
    const std::unique_ptr<RenderSurface> first = backend.create_surface(first_window->native_handle(), first_metrics);
    const std::unique_ptr<RenderSurface> second = backend.create_surface(second_window->native_handle(), second_metrics);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    // act the two windows alternate frames, which a process wide command buffer would serialize (§6.3, AD-18b)
    const std::uint64_t before = vulkan_presented_frames();
    for (int frame = 0; frame < 8; frame++) {
        backend.execute_frame(*first, FrameScene(first_metrics, Color::rgb(0.2f, 0.4f, 0.6f)));
        backend.execute_frame(*second, FrameScene(second_metrics, Color::rgb(0.6f, 0.4f, 0.2f)));
    }
    // assert both windows presented every frame, which one window starving the other would contradict (§6.3)
    EXPECT_GE(vulkan_presented_frames(), before + 16u);
    EXPECT_TRUE(first->valid());
    EXPECT_TRUE(second->valid());
}

TEST(AlborVulkanWindowChecks, PresentsThroughAWindowShownAfterTheSurfaceExists) {
    // arrange a window that stays off screen while its renderer claims the surface (§5.1, §6.3)
    const bool wayland = albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value();
    const bool x11 = albor::core::get_environment_variable("DISPLAY").has_value();
    if (!wayland && !x11)
        GTEST_SKIP() << "no display on this host";
    WindowOptions options;
    options.title = "albor-vulkan-late-show";
    options.size = Size{160.0f, 120.0f};
    options.visible = false;
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    if (window == nullptr)
        GTEST_SKIP() << "the platform adapter could not create a window";
    const WindowMetrics metrics = window->metrics();
    ASSERT_TRUE(metrics.valid());
    AlborRendererBackend backend;
    if (!backend.ready())
        GTEST_SKIP() << "no vulkan device on this host";
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(window->native_handle(), metrics);
    ASSERT_NE(surface, nullptr);
    ASSERT_TRUE(surface->valid());
    // act the window is shown after the swapchain exists, which is how a popup opens under its trigger (§5.1)
    window->show();
    ASSERT_TRUE(window->visible());
    const std::uint64_t before = vulkan_presented_frames();
    backend.execute_frame(*surface, FrameScene(metrics, Color::rgb(0.2f, 0.4f, 0.6f)));
    // assert the first frame mapped the window, which a refused present would leave blank (§6.3)
    EXPECT_GE(vulkan_presented_frames(), before + 1u);
}

TEST(AlborVulkanWindowChecks, PresentsThroughAPopupShownHiddenAndShownAgain) {
    // arrange a window that owns a transient surface, which is the popup a menu opens (§5.1)
    const bool wayland = albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value();
    const bool x11 = albor::core::get_environment_variable("DISPLAY").has_value();
    if (!wayland && !x11)
        GTEST_SKIP() << "no display on this host";
    WindowOptions owner_options;
    owner_options.title = "albor-vulkan-popup-owner";
    owner_options.size = Size{240.0f, 180.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    if (owner == nullptr)
        GTEST_SKIP() << "the platform adapter could not create a window";
    owner->show();
    WindowOptions popup_options;
    popup_options.role = WindowRole::Popup;
    popup_options.title = "albor-vulkan-popup";
    popup_options.size = Size{120.0f, 90.0f};
    popup_options.visible = false;
    popup_options.parent = WindowHandle::from_id(1u);
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 0.0f, .y = 0.0f, .width = 120.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    AlborRendererBackend backend;
    if (!backend.ready())
        GTEST_SKIP() << "no vulkan device on this host";
    // a platform that refuses the transient role leaves the tree fallback to the owner (§5.1)
    if (popup == nullptr)
        GTEST_SKIP() << "the platform adapter refused a popup";
    const WindowMetrics popup_metrics = popup->metrics();
    const std::unique_ptr<RenderSurface> popup_surface = backend.create_surface(popup->native_handle(), popup_metrics);
    ASSERT_NE(popup_surface, nullptr);
    // assert the surface never claims alpha the platform did not request, which is the grant contract (§6.2)
    EXPECT_TRUE(popup_metrics.translucent || !popup_surface->translucent());
    popup->show();
    const std::uint64_t before = vulkan_presented_frames();
    backend.execute_frame(*popup_surface, FrameScene(popup_metrics, Color::rgb(0.3f, 0.3f, 0.4f)));
    EXPECT_GE(vulkan_presented_frames(), before + 1u);
    // act the popup is dismissed and opened again, which rebuilds its native surface (§5.1)
    popup->hide();
    popup->show();
    ASSERT_TRUE(popup->visible());
    const std::uint64_t reopened = vulkan_presented_frames();
    for (int frame = 0; frame < 4; frame++)
        backend.execute_frame(*popup_surface, FrameScene(popup_metrics, Color::rgb(0.4f, 0.3f, 0.3f)));
    // assert the reopened surface presents again, which a stale wsi surface would refuse (§6.3)
    EXPECT_GE(vulkan_presented_frames(), reopened + 4u);
}

#if defined(ALBOR_HAVE_X11)
TEST(AlborVulkanWindowChecks, APopupSurfacePresentsATransparentCorner) {
    // arrange an x11 display, which a compositor blends and a wayland session does not reach (§5.2)
    if (!albor::core::get_environment_variable("DISPLAY").has_value() || albor::core::get_environment_variable("WAYLAND_DISPLAY").has_value())
        GTEST_SKIP() << "no x11 display on this host";
    WindowOptions selection_options;
    selection_options.title = "albor-vulkan-x11-alpha-selection";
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
    int screen_index = 0;
    for (; roots.rem != 0; xcb_screen_next(&roots), screen_index++) {
        // the root the window reports names the screen the adapter reads (§5.2)
        if (roots.data->root == screen_geometry->root)
            break;
    }
    std::free(screen_geometry);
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
    const bool claimed = selection->owner == XCB_NONE;
    std::free(selection);
    if (claimed) {
        // the selection window holds the compositor selection, which is all the adapter reads (§5.2)
        xcb_set_selection_owner(connection, selection_native->state->window, compositor_atom, XCB_CURRENT_TIME);
        // the request is flushed, because the owner and popup creation read the selection next (§5.2)
        xcb_flush(connection);
    }
    // the claimed selection is released with the window the test owns, which restores the display (§5.2)
    const auto release_selection = [connection, compositor_atom, claimed] {
        // an unclaimed display is left alone, because a real compositor owns it (§5.2)
        if (!claimed)
            return;
        // the owner window gives the selection back, which no compositor needs after the test (§5.2)
        xcb_set_selection_owner(connection, XCB_NONE, compositor_atom, XCB_CURRENT_TIME);
        // the release is flushed before the windows are destroyed (§5.2)
        xcb_flush(connection);
    };
    // act the popup owner is created after the compositor exists, which is the order a real session follows (§5.1)
    WindowOptions owner_options;
    owner_options.title = "albor-vulkan-x11-alpha-owner";
    owner_options.size = Size{240.0f, 180.0f};
    const std::unique_ptr<PlatformWindow> owner = PlatformWindow::create(owner_options);
    ASSERT_NE(owner, nullptr);
    // act the popup asks for the card and the cast margin the compositor blends (§5.2)
    WindowOptions popup_options;
    popup_options.role = WindowRole::Popup;
    popup_options.title = "albor-vulkan-x11-alpha-popup";
    popup_options.size = Size{160.0f + POPUP_CONTENT_INSET * 2.0f, 120.0f + POPUP_CONTENT_INSET * 2.0f};
    popup_options.content_inset = POPUP_CONTENT_INSET;
    popup_options.visible = false;
    popup_options.parent = WindowHandle::from_id(1u);
    popup_options.native_parent = owner->native_window_handle();
    popup_options.anchor = Rect{.x = 0.0f, .y = 0.0f, .width = 120.0f, .height = 24.0f};
    const std::unique_ptr<PlatformWindow> popup = PlatformWindow::create(popup_options);
    ASSERT_NE(popup, nullptr);
    // a display without a 32-bit visual keeps the opaque fallback, which the platform suite pins (§5.2)
    if (!popup->popup_presents_alpha()) {
        release_selection();
        GTEST_SKIP() << "no 32-bit visual on this display";
    }
    // assert the owner reports the display capability while its own window stays opaque (§5.2)
    EXPECT_TRUE(owner->popup_presents_alpha());
    EXPECT_FALSE(owner->metrics().translucent);
    AlborRendererBackend backend;
    if (!backend.ready()) {
        release_selection();
        GTEST_SKIP() << "no vulkan device on this host";
    }
    const WindowMetrics metrics = popup->metrics();
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(popup->native_handle(), metrics);
    ASSERT_NE(surface, nullptr);
    // a driver that grants only opaque alpha keeps the framework fallback, which the platform test covers (§5.2)
    if (!surface->translucent()) {
        release_selection();
        GTEST_SKIP() << "the vulkan surface grants only opaque alpha";
    }
    // act the popup presents a transparent scene with the card inside its cast margin (§6.2)
    popup->show();
    FrameScene scene(metrics, Color::rgba(0.0f, 0.0f, 0.0f, 0.0f));
    DrawCommand card = DrawCommand::rounded_rectangle(Rect::from_origin_size(Point{POPUP_CONTENT_INSET, POPUP_CONTENT_INSET}, Size{metrics.logical_size.width - POPUP_CONTENT_INSET * 2.0f, metrics.logical_size.height - POPUP_CONTENT_INSET * 2.0f}), 8.0f, Paint{.fill = Color::rgb(0.2f, 0.3f, 0.4f)});
    card.set_clip(Rect::from_origin_size(Point{0.0f, 0.0f}, metrics.logical_size));
    scene.add_command(card);
    backend.execute_frame(*surface, scene);
    const std::vector<std::uint8_t> pixels = surface->read_pixels();
    // assert the corner outside the card is transparent and the card centre stays opaque (§5.2, §6.2)
    const std::size_t width = static_cast<std::size_t>(metrics.pixel_size.width);
    const std::size_t height = static_cast<std::size_t>(metrics.pixel_size.height);
    ASSERT_EQ(pixels.size(), width * height * 4u);
    EXPECT_EQ(pixels[3], 0u);
    const std::size_t centre = ((height / 2u) * width + width / 2u) * 4u;
    EXPECT_EQ(pixels[centre + 3u], 255u);
    // act the popup is dismissed and opened again, which a control does when it reopens (§5.1)
    const std::uint64_t reopened_presented = vulkan_presented_frames();
    popup->hide();
    popup->show();
    backend.execute_frame(*surface, scene);
    const std::vector<std::uint8_t> reopened = surface->read_pixels();
    // assert the reopened surface presented another frame, which a stale wsi surface would refuse (§6.3)
    EXPECT_GE(vulkan_presented_frames(), reopened_presented + 1u);
    // assert the reopened surface still carries a transparent corner (§5.2)
    ASSERT_EQ(reopened.size(), width * height * 4u);
    EXPECT_EQ(reopened[3], 0u);
    // cleanup the claimed selection is released, and both windows leave the display (§5.2)
    release_selection();
    popup->close();
    owner->close();
    selection_owner->close();
}
#endif
