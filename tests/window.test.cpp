#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "albor/render/icon_set.h"
#include "albor/render/resource_factory.h"
#include "albor/ui/ui_event.h"
#include "albor/ui/ui_node.h"
#include "albor/window/platform_window_factory.h"
#include "albor/window/popup_host.h"
#include "albor/window/popup_placement.h"
#include "albor/window/window.h"
#include "albor/window/window_handle.h"
#include "albor/window/window_metrics.h"
#include "albor/window/window_options.h"
#include "albor/window/window_registry.h"

using namespace albor;

namespace
{
    // the native window test double, which records what the framework asked it to do (§5.3)
    class TestPlatformWindow final : public PlatformWindow
    {
    public:
        // the default double counts nothing, which is what a test that only forwards calls needs
        TestPlatformWindow() = default;

        // the double counts its closes into a counter the test also holds, because the double is destroyed together with the window and its own flag would not survive to be read
        explicit TestPlatformWindow(std::shared_ptr<int> close_counter) :
            m_close_counter(std::move(close_counter)) {}

        // the double reports that its listener was detached through a flag the test also holds, because the double dies with the window and its own member would not survive to be read
        explicit TestPlatformWindow(std::shared_ptr<bool> detached_flag) :
            m_detached_flag(std::move(detached_flag)) {}

        // the listener the framework attached, which the double raises events into
        PlatformWindowListener* listener = nullptr;

        // how many times the native window was shown
        std::size_t show_count = 0;

        // how many times the native window was asked to take key status (§5.1)
        std::size_t activations = 0;

        // how many times the native window was hidden
        std::size_t hide_count = 0;

        // how many frames the framework requested
        std::size_t frame_requests = 0;

        // whether the native window is on screen
        bool is_visible = false;

        // whether the native window was closed
        bool was_closed = false;

        // the title the framework last wrote
        std::string title;

        // the size the framework last asked for
        Size requested_size;

        // the metrics the native window reports, which a test changes to simulate a resize
        WindowMetrics reported = WindowMetrics::from_logical(Size{640.0f, 480.0f}, 1.0f);

        void set_listener(PlatformWindowListener* attached) override {
            listener = attached;
            // a test that only watches the detach never reads the member, because the double dies with the window
            if (attached == nullptr && m_detached_flag)
                *m_detached_flag = true;
        }

        void activate() override {
            // the activation is counted, which is how a test observes focus moving (§5.1)
            activations++;
            is_visible = true;
        }

        void show() override {
            show_count++;
            is_visible = true;
            // a platform may report while it presents the window, so the raise proves the binding was in time (§5.3)
            if (listener != nullptr)
                listener->on_platform_resize(reported);
        }

        void hide() override {
            hide_count++;
            is_visible = false;
        }

        void set_title(std::string_view value) override { title = std::string(value); }

        void set_size(Size size) override { requested_size = size; }

        [[nodiscard]] WindowMetrics metrics() const override { return reported; }

        [[nodiscard]] NativeWindowHandle native_handle() const override {
            // the double wraps its own member, so a handle resolves to something with a stable address
            return NativeWindowHandle::from_object(&layer);
        }

        void request_frame() override { frame_requests++; }

        [[nodiscard]] bool frame_requested() const override { return frame_requests > 0; }

        [[nodiscard]] bool visible() const override { return is_visible; }

        void close() override {
            was_closed = true;
            is_visible = false;
            // a test that only counts closes never reads the flag, because the double dies with the window
            if (m_close_counter)
                (*m_close_counter)++;
            // a real platform reports the close it just performed, which is the Closed notification of §5.2
            if (listener != nullptr)
                listener->on_platform_closed();
        }

        // the opaque object a renderer backend would attach to, which the handle wraps (§3.5)
        int layer = 0;

        // how many times the framework dismissed the popup this window presents (§5.1)
        std::size_t dismissals = 0;

        // the cast margin the framework last replaced, which a refused grant clears (§5.2)
        float content_inset = 0.0f;

        void dismiss_popup() override { dismissals++; }

        void set_content_inset(float inset) override { content_inset = inset; }

    private:
        // the counter the double reports its close into, which the test also holds
        std::shared_ptr<int> m_close_counter;

        // the flag the double reports its detach into, which the test also holds
        std::shared_ptr<bool> m_detached_flag;
    };
} // namespace

TEST(WindowOptions, DefaultIsTheDocumentedEightHundredBySixHundred) {
    // arrange, act
    const WindowOptions options;
    // assert
    EXPECT_FLOAT_EQ(options.size.width, 800.0f);
    EXPECT_FLOAT_EQ(options.size.height, 600.0f);
}

TEST(WindowOptions, DefaultCarriesATitle) {
    // arrange, act
    const WindowOptions options;
    // assert
    EXPECT_FALSE(options.title.empty());
}

TEST(WindowOptions, DefaultIsANormalUnrestrictedWindow) {
    // arrange, act
    const WindowOptions options;
    // assert
    EXPECT_EQ(options.role, WindowRole::Normal);
    EXPECT_EQ(options.modality, Modality::None);
    EXPECT_FALSE(options.resizable.has_value());
    EXPECT_FALSE(options.minimizable.has_value());
    EXPECT_FALSE(options.maximizable.has_value());
    EXPECT_FALSE(options.closable.has_value());
    EXPECT_TRUE(options.visible);
}

TEST(WindowOptions, DefaultNormalResolvesEveryChromeAction) {
    // arrange, act
    const WindowOptions options;
    // assert
    const WindowChrome chrome = options.chrome();
    EXPECT_TRUE(chrome.resizable);
    EXPECT_TRUE(chrome.minimizable);
    EXPECT_TRUE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
    EXPECT_TRUE(options.allows_resize());
    EXPECT_TRUE(options.allows_minimize());
    EXPECT_TRUE(options.allows_maximize());
    EXPECT_TRUE(options.allows_close());
}

TEST(WindowOptions, ADialogDefaultsToCloseOnly) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_FALSE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
    EXPECT_FALSE(options.allows_resize());
    EXPECT_FALSE(options.allows_minimize());
    EXPECT_FALSE(options.allows_maximize());
    EXPECT_TRUE(options.allows_close());
}

TEST(WindowOptions, AToolDefaultsToResizeAndCloseOnly) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Tool;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_TRUE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
}

TEST(WindowOptions, APopupCarriesNoChrome) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Popup;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_FALSE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_FALSE(chrome.closable);
}

TEST(WindowOptions, AResizableDialogOverrideKeepsMinimizeAndMaximizeOff) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = true;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_TRUE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
}

TEST(WindowOptions, AMinimizableDialogOverrideWorksWithoutResize) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.minimizable = true;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_FALSE(chrome.resizable);
    EXPECT_TRUE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, AMaximizableDialogNeedsResize) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.maximizable = true;
    // act, assert
    EXPECT_FALSE(options.valid());
    EXPECT_STREQ(options.validation_error(), "a maximizable window must be resizable");
}

TEST(WindowOptions, AResizableMaximizableDialogProducesTheRequestedChrome) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = true;
    options.maximizable = true;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_TRUE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_TRUE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, ANonClosableNormalWindowDropsOnlyTheCloseAction) {
    // arrange
    WindowOptions options;
    options.closable = false;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_TRUE(chrome.resizable);
    EXPECT_TRUE(chrome.minimizable);
    EXPECT_TRUE(chrome.maximizable);
    EXPECT_FALSE(chrome.closable);
}

TEST(WindowOptions, AFixedNormalWindowResolvesMinimizeAndMaximizeOff) {
    // arrange
    WindowOptions options;
    options.resizable = false;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_FALSE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
    EXPECT_FALSE(options.allows_resize());
    EXPECT_FALSE(options.allows_minimize());
    EXPECT_FALSE(options.allows_maximize());
    EXPECT_TRUE(options.allows_close());
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, AFixedWindowKeepsAnExplicitMinimize) {
    // arrange
    WindowOptions options;
    options.resizable = false;
    options.minimizable = true;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_FALSE(chrome.resizable);
    EXPECT_TRUE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, AFixedToolWindowResolvesMinimizeAndMaximizeOff) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Tool;
    options.resizable = false;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_FALSE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
}

TEST(WindowOptions, AFixedDialogResolvesMinimizeAndMaximizeOff) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = false;
    // act
    const WindowChrome chrome = options.chrome();
    // assert
    EXPECT_FALSE(chrome.resizable);
    EXPECT_FALSE(chrome.minimizable);
    EXPECT_FALSE(chrome.maximizable);
    EXPECT_TRUE(chrome.closable);
}

TEST(WindowOptions, APopupRejectsEveryChromeOverride) {
    // arrange
    WindowOptions with_resize;
    with_resize.role = WindowRole::Popup;
    with_resize.resizable = false;
    WindowOptions with_minimize;
    with_minimize.role = WindowRole::Popup;
    with_minimize.minimizable = true;
    WindowOptions with_maximize;
    with_maximize.role = WindowRole::Popup;
    with_maximize.maximizable = true;
    WindowOptions with_close;
    with_close.role = WindowRole::Popup;
    with_close.closable = true;
    // act, assert
    EXPECT_FALSE(with_resize.valid());
    EXPECT_STREQ(with_resize.validation_error(), "a popup window cannot override its chrome");
    EXPECT_FALSE(with_minimize.valid());
    EXPECT_STREQ(with_minimize.validation_error(), "a popup window cannot override its chrome");
    EXPECT_FALSE(with_maximize.valid());
    EXPECT_STREQ(with_maximize.validation_error(), "a popup window cannot override its chrome");
    EXPECT_FALSE(with_close.valid());
    EXPECT_STREQ(with_close.validation_error(), "a popup window cannot override its chrome");
}

TEST(WindowOptions, AnExplicitDefaultFlagDiffersFromAnUnsetFlag) {
    // arrange
    const WindowOptions unset;
    WindowOptions explicit_default;
    explicit_default.resizable = true;
    // act, assert
    EXPECT_EQ(unset.chrome(), explicit_default.chrome());
    EXPECT_NE(unset, explicit_default);
}

TEST(WindowOptions, TheDefaultOptionsAreValid) {
    // arrange, act
    const WindowOptions options;
    // assert
    EXPECT_TRUE(options.valid());
    EXPECT_EQ(options.validation_error(), nullptr);
}

TEST(WindowOptions, TheDefaultOptionsCarryNoIconOrApplicationId) {
    // arrange, act
    const WindowOptions options;
    // assert
    EXPECT_EQ(options.icon, nullptr);
    EXPECT_TRUE(options.application_id.empty());
}

TEST(WindowOptions, EqualityComparesTheIconAndIdentity) {
    // arrange
    const WindowOptions first;
    WindowOptions same;
    WindowOptions other_icon;
    other_icon.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{});
    WindowOptions other_identity;
    other_identity.application_id = "org.example.app";
    // act, assert
    EXPECT_EQ(first, same);
    EXPECT_NE(first, other_icon);
    EXPECT_NE(first, other_identity);
}

TEST(IconSet, DropsNullHandlesAndKeepsTheDeclaredOrder) {
    // arrange
    ResourceFactory factory;
    const std::vector<std::uint8_t> small_pixels(2u * 2u * 4u, 0);
    const std::vector<std::uint8_t> large_pixels(4u * 4u * 4u, 0);
    const std::shared_ptr<const ImageResource> small = factory.create_image(2, 2, ImageFormat::RGBA8, small_pixels);
    const std::shared_ptr<const ImageResource> large = factory.create_image(4, 4, ImageFormat::RGBA8, large_pixels);
    ASSERT_NE(small, nullptr);
    ASSERT_NE(large, nullptr);
    // act
    const IconSet icons({small, nullptr, large});
    // assert
    ASSERT_EQ(icons.sizes().size(), 2u);
    EXPECT_EQ(icons.sizes()[0], small);
    EXPECT_EQ(icons.sizes()[1], large);
    EXPECT_EQ(icons.largest(), large);
}

TEST(IconSet, DropsMalformedImages) {
    // arrange a valid image beside a zero extent and a buffer shorter than its extent (§6.4)
    ResourceFactory factory;
    const std::vector<std::uint8_t> valid_pixels(2u * 2u * 4u, 0);
    const std::vector<std::uint8_t> short_pixels(4u, 0);
    const std::shared_ptr<const ImageResource> valid = factory.create_image(2, 2, ImageFormat::RGBA8, valid_pixels);
    const std::shared_ptr<const ImageResource> empty_extent = std::make_shared<const ImageResource>(1u, 0u, 2u, ImageFormat::RGBA8, short_pixels);
    const std::shared_ptr<const ImageResource> short_buffer = std::make_shared<const ImageResource>(2u, 2u, 2u, ImageFormat::RGBA8, short_pixels);
    ASSERT_NE(valid, nullptr);
    ASSERT_NE(empty_extent, nullptr);
    ASSERT_NE(short_buffer, nullptr);
    // act
    const IconSet icons({valid, empty_extent, short_buffer});
    // assert
    ASSERT_EQ(icons.sizes().size(), 1u);
    EXPECT_EQ(icons.sizes()[0], valid);
}

TEST(IconSet, ClosestToSelectsTheNearestExtent) {
    // arrange
    ResourceFactory factory;
    const std::shared_ptr<const ImageResource> image16 = factory.create_image(16, 16, ImageFormat::RGBA8, std::vector<std::uint8_t>(16u * 16u * 4u, 0));
    const std::shared_ptr<const ImageResource> image32 = factory.create_image(32, 32, ImageFormat::RGBA8, std::vector<std::uint8_t>(32u * 32u * 4u, 0));
    const std::shared_ptr<const ImageResource> image48 = factory.create_image(48, 48, ImageFormat::RGBA8, std::vector<std::uint8_t>(48u * 48u * 4u, 0));
    ASSERT_NE(image16, nullptr);
    ASSERT_NE(image32, nullptr);
    ASSERT_NE(image48, nullptr);
    const IconSet icons({image16, image32, image48});
    // act, assert
    EXPECT_EQ(icons.closest_to(20), image16);
    EXPECT_EQ(icons.closest_to(30), image32);
    EXPECT_EQ(icons.closest_to(100), image48);
}

TEST(IconSet, AnEmptySetHandsBackNothing) {
    // arrange, act
    const IconSet icons({});
    // assert
    EXPECT_TRUE(icons.sizes().empty());
    EXPECT_EQ(icons.largest(), nullptr);
    EXPECT_EQ(icons.closest_to(32), nullptr);
}

TEST(WindowOptions, AnEmptyTitleIsRefused) {
    // arrange
    WindowOptions options;
    options.title.clear();
    // act, assert
    EXPECT_FALSE(options.valid());
}

TEST(WindowOptions, TheEmptyTitleErrorNamesTheTitle) {
    // arrange
    WindowOptions options;
    options.title.clear();
    // act
    const char* error = options.validation_error();
    // assert
    EXPECT_NE(error, nullptr);
    EXPECT_STREQ(error, "window title must not be empty");
}

TEST(WindowOptions, ANonEmptyTitleIsAccepted) {
    // arrange
    WindowOptions options;
    options.title = "Albor";
    // act, assert
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, TheEmptyTitleIsRefusedBeforeTheSize) {
    // arrange
    WindowOptions options;
    options.title.clear();
    options.size.width = 0.0f;
    // act
    const char* error = options.validation_error();
    // assert the title is checked first, so an option set with two faults names the one that blocks creation (§5.1)
    EXPECT_STREQ(error, "window title must not be empty");
}

TEST(WindowOptions, AnEmptyWidthIsRefused) {
    // arrange
    WindowOptions options;
    options.size.width = 0.0f;
    // act, assert
    EXPECT_FALSE(options.valid());
}

TEST(WindowOptions, AnEmptyHeightIsRefused) {
    // arrange
    WindowOptions options;
    options.size.height = 0.0f;
    // act, assert
    EXPECT_FALSE(options.valid());
}

TEST(WindowOptions, ANegativeSizeIsRefused) {
    // arrange
    WindowOptions options;
    options.size = Size{-100.0f, 100.0f};
    // act, assert
    EXPECT_FALSE(options.valid());
}

TEST(WindowOptions, AContentInsetThatLeavesNoContentIsRefused) {
    // arrange a window whose cast inset covers its whole height (§5.2)
    WindowOptions options;
    options.size = Size{100.0f, 80.0f};
    options.content_inset = 40.0f;
    // act, assert the inset is refused, because no content area is left (§5.2)
    EXPECT_FALSE(options.valid());
    // assert a smaller inset leaves a content area, which the platform accepts (§5.2)
    options.content_inset = 39.0f;
    EXPECT_TRUE(options.valid());
}

TEST(PlatformWindow, ADefaultWindowReservesNoMarginAndDismissesNothing) {
    // arrange a platform half that overrides nothing but the required surface, which is the smallest backend (§5.3)
    class BareWindow final : public PlatformWindow
    {
    public:
        void set_listener(PlatformWindowListener*) override {}
        void show() override {}
        void activate() override {}
        void hide() override {}
        void set_title(std::string_view) override {}
        void set_size(Size) override {}
        [[nodiscard]] WindowMetrics metrics() const override { return WindowMetrics::from_logical(Size{1.0f, 1.0f}, 1.0f); }
        [[nodiscard]] NativeWindowHandle native_handle() const override { return NativeWindowHandle{}; }
        void request_frame() override {}
        [[nodiscard]] bool frame_requested() const override { return false; }
        [[nodiscard]] bool visible() const override { return false; }
        void close() override {}
    };
    BareWindow window;
    // act assert a platform that answers none of the popup questions reserves nothing and claims no alpha (§5.2)
    EXPECT_FLOAT_EQ(window.popup_shadow_inset(), 0.0f);
    EXPECT_FALSE(window.popup_presents_alpha());
    EXPECT_FALSE(window.popup_shadow_from_window_server());
    EXPECT_FALSE(window.native_window_handle().valid());
    // act the two writes are accepted as no operations, because there is no margin and no surface to dismiss (§5.2)
    window.invalidate_popup_shadow();
    window.set_content_inset(12.0f);
    window.dismiss_popup();
    // assert the default appearance is the portable one, which a backend that does not query the system reports (§5.3)
    EXPECT_EQ(window.system_appearance().scheme, ColorScheme::Dark);
}

TEST(PopupHost, AHostWithoutItsOwnReadingForwardsToOpenPopup) {
    // arrange a host that implements only the required surface, so the default request is the one under test (§5.2)
    class BareHost final : public PopupHost
    {
    public:
        // the request the host received, which the default forwards unchanged (§5.1)
        Size size{};
        float forwarded_inset = -1.0f;
        std::size_t opens = 0;

        [[nodiscard]] WindowHandle open_popup(const UiNode&, Rect, Size requested, PopupRootBuilder, Color, std::function<void()>) override {
            size = requested;
            opens++;
            return WindowHandle::from_id(7u);
        }

        void close_popup(WindowHandle) override {}
        void show_popup(WindowHandle) override {}
        void destroy_popup(WindowHandle) override {}
    };
    BareHost host;
    const UiNode anchor_node;
    // act a control asks for a cast margin the host does not distinguish (§5.2)
    const WindowHandle handle = host.open_popup_with_inset(anchor_node, Rect{}, Size{120.0f, 40.0f}, PopupRootBuilder{}, Color::rgb(0.0f, 0.0f, 0.0f), [] {}, 24.0f);
    // assert the request reached the plain opening with the same extent, and its answer came back (§5.1)
    EXPECT_TRUE(handle.valid());
    EXPECT_EQ(host.opens, 1U);
    EXPECT_FLOAT_EQ(host.size.width, 120.0f);
    EXPECT_FLOAT_EQ(host.size.height, 40.0f);
}

TEST(Window, AWindowWithoutAPlatformAnswersNoPopupQuestion) {
    // arrange a window the platform refused, which still carries the options it was created with (§5.1)
    WindowOptions options;
    options.role = WindowRole::Popup;
    options.content_inset = 20.0f;
    Window window(WindowHandle::from_id(3u), options, nullptr);
    // act, assert no platform means no grant and no window server, so every popup question answers the quiet default (§5.2)
    EXPECT_FALSE(window.popup_presents_alpha());
    EXPECT_FALSE(window.popup_shadow_from_window_server());
    // act the writes are accepted as no operations, because no surface stands behind them (§5.2)
    window.invalidate_popup_shadow();
    window.set_content_inset(0.0f);
    window.dismiss_popup();
}

TEST(Window, ANativeWindowDismissesAndReleasesThroughItsPlatform) {
    // arrange a window over the double, which records the two popup writes (§5.2)
    auto platform = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* native = platform.get();
    WindowOptions options;
    options.role = WindowRole::Popup;
    Window window(WindowHandle::from_id(5u), options, std::move(platform));
    // act assert the framework's dismissal reaches the platform, which is the one notification path (§5.1)
    window.dismiss_popup();
    EXPECT_EQ(native->dismissals, 1U);
    // act assert a replaced margin reaches the platform, which its placement reads (§5.2)
    window.set_content_inset(0.0f);
    EXPECT_FLOAT_EQ(native->content_inset, 0.0f);
    window.set_content_inset(18.0f);
    EXPECT_FLOAT_EQ(native->content_inset, 18.0f);
}

TEST(PopupPlacement, TheCardGeometrySitsOneMarginInsideTheSurface) {
    // arrange a popup surface that carries a cast margin on every side (§5.2)
    const Size surface{200.0f + 24.0f * 2.0f, 120.0f + 24.0f * 2.0f};
    // act
    const Rect card = popup_window_geometry(surface, 24.0f);
    // assert the card is the surface without its margin, which is the rectangle the compositor places (§5.2)
    EXPECT_EQ(card, Rect::from_origin_size(Point{24.0f, 24.0f}, Size{200.0f, 120.0f}));
    // assert the margin is the same on both ends of each axis, which keeps a flip symmetric (§5.2)
    EXPECT_FLOAT_EQ(card.y, surface.height - (card.y + card.height));
    // assert the width is the card the caller asked for, so the surface never grows the content (§5.2)
    EXPECT_FLOAT_EQ(card.width, 200.0f);
}

TEST(PopupPlacement, ATriggerShorterThanTheMarginDoesNotShrinkTheCard) {
    // arrange a surface whose margin is larger than the height of the trigger it hangs from (§5.2)
    const Size surface{280.0f, 220.0f};
    const float inset = 24.0f;
    // act
    const Rect card = popup_window_geometry(surface, inset);
    // assert the card keeps the extent the caller asked for, because the trigger height plays no part in it (§5.2)
    EXPECT_FLOAT_EQ(card.width, surface.width - inset * 2.0f);
    EXPECT_FLOAT_EQ(card.height, surface.height - inset * 2.0f);
    // assert the vertical margins stay equal, which is what lets a flip land flush for any trigger (§5.2)
    EXPECT_FLOAT_EQ(card.y, surface.height - (card.y + card.height));
}

TEST(PopupPlacement, ASurfaceWithoutAMarginIsItsOwnGeometry) {
    // arrange a popup whose card paints no cast, so its surface is the card itself (§5.2)
    const Size surface{60.0f, 24.0f};
    // act, assert the geometry covers the whole surface (§5.2)
    EXPECT_EQ(popup_window_geometry(surface, 0.0f), Rect::from_origin_size(Point{0.0f, 0.0f}, surface));
    // act, assert a negative margin or one that is not a number reserves nothing (§5.2)
    EXPECT_EQ(popup_window_geometry(surface, -8.0f), Rect::from_origin_size(Point{0.0f, 0.0f}, surface));
    EXPECT_EQ(popup_window_geometry(surface, std::numeric_limits<float>::quiet_NaN()), Rect::from_origin_size(Point{0.0f, 0.0f}, surface));
}

TEST(PopupPlacement, AMarginWiderThanTheSurfaceKeepsOneDrawablePixel) {
    // arrange a surface the margin would consume entirely, which a refused layout leaves behind (§5.2)
    const Size surface{30.0f, 30.0f};
    // act
    const Rect card = popup_window_geometry(surface, 40.0f);
    // assert the geometry stays drawable rather than inverting, so the compositor is never told a negative size (§5.2)
    EXPECT_GE(card.width, 1.0f);
    EXPECT_GE(card.height, 1.0f);
}

TEST(PopupPlacement, APressOverTheTriggerBelongsToTheOwner) {
    // arrange the trigger a popup hangs from, which the reserved margin covers (§5.2)
    const Rect trigger = Rect::from_origin_size(Point{20.0f, 40.0f}, Size{120.0f, 28.0f});
    // act, assert the trigger reclaims a press inside it, so the control stays clickable (§5.2)
    EXPECT_EQ(popup_margin_press_target(trigger, Point{80.0f, 50.0f}), PopupPressTarget::Owner);
    // act, assert the edges of the trigger belong to it as well (§5.2)
    EXPECT_EQ(popup_margin_press_target(trigger, Point{20.0f, 40.0f}), PopupPressTarget::Owner);
    // act, assert a press past the trigger's right or bottom edge dismisses the popup (§5.2)
    EXPECT_EQ(popup_margin_press_target(trigger, Point{140.0f, 50.0f}), PopupPressTarget::Dismiss);
    EXPECT_EQ(popup_margin_press_target(trigger, Point{80.0f, 68.0f}), PopupPressTarget::Dismiss);
    // act, assert a press that left the owner entirely dismisses the popup (§5.2)
    EXPECT_EQ(popup_margin_press_target(trigger, Point{-1.0f, -1.0f}), PopupPressTarget::Dismiss);
}

TEST(WindowOptions, ValidationErrorNamesTheOffendingField) {
    // arrange
    WindowOptions options;
    options.size.width = -1.0f;
    // act
    const char* error = options.validation_error();
    // assert
    ASSERT_NE(error, nullptr);
    EXPECT_STREQ(error, "window size must be positive");
}

TEST(WindowOptions, AValidOptionSetReportsNoError) {
    // arrange, act
    const WindowOptions options;
    // act
    const char* error = options.validation_error();
    // assert
    EXPECT_EQ(error, nullptr);
}

TEST(WindowOptions, AModalPopupIsRefused) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Popup;
    options.modality = Modality::WindowModal;
    // act, assert
    EXPECT_FALSE(options.valid());
}

TEST(WindowOptions, AModalToolIsRefused) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Tool;
    options.modality = Modality::ApplicationModal;
    // act, assert
    EXPECT_FALSE(options.valid());
}

TEST(WindowOptions, ANonModalPopupIsAccepted) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Popup;
    options.modality = Modality::None;
    // act, assert
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, AModalDialogIsAccepted) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.modality = Modality::ApplicationModal;
    // act, assert
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, AWindowModalDialogNeedsAParent) {
    // arrange a window modal dialog that names no owner (§5.1)
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.modality = Modality::WindowModal;
    // act
    const char* error = options.validation_error();
    // assert the modal is refused, because there is no window to block (§5.1)
    ASSERT_NE(error, nullptr);
    EXPECT_NE(std::string_view(error).find("needs a parent"), std::string_view::npos);
}

TEST(WindowOptions, AWindowModalDialogWithAParentIsAccepted) {
    // arrange a window modal dialog that names the window it blocks (§5.1)
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.modality = Modality::WindowModal;
    options.parent = WindowHandle::from_id(1);
    // act, assert
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, ADialogAcceptsTheDialogConventions) {
    // arrange a dialog that opts out of the escape convention (§8.3)
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.dialog.escape_dismisses = false;
    // act, assert the conventions describe a dialog, so a dialog may change them (§8.3)
    EXPECT_TRUE(options.valid());
}

TEST(WindowOptions, ANormalWindowRefusesTheDialogConventions) {
    // arrange a normal window that asks for a dialog focus policy (§8.3)
    WindowOptions options;
    options.role = WindowRole::Normal;
    options.dialog.focus_first_control = false;
    // act
    const char* error = options.validation_error();
    // assert the conventions are refused loudly rather than silently ignored (§5.1)
    ASSERT_NE(error, nullptr);
    EXPECT_NE(std::string_view(error).find("dialog conventions"), std::string_view::npos);
}

TEST(WindowOptions, ANormalWindowIsTopLevel) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Normal;
    // act, assert
    EXPECT_TRUE(options.is_top_level());
}

TEST(WindowOptions, ADialogWindowIsTopLevel) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    // act, assert
    EXPECT_TRUE(options.is_top_level());
}

TEST(WindowOptions, AToolWindowIsNotTopLevel) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Tool;
    // act, assert
    EXPECT_FALSE(options.is_top_level());
}

TEST(WindowOptions, APopupWindowIsNotTopLevel) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Popup;
    // act, assert
    EXPECT_FALSE(options.is_top_level());
}

TEST(WindowOptions, EqualityComparesEveryField) {
    // arrange
    const WindowOptions first;
    WindowOptions same;
    WindowOptions other;
    other.resizable = false;
    // act, assert
    EXPECT_EQ(first, same);
    EXPECT_NE(first, other);
}

TEST(WindowMetrics, FromLogicalKeepsTheLogicalSize) {
    // arrange
    const Size logical{800.0f, 600.0f};
    // act
    const WindowMetrics metrics = WindowMetrics::from_logical(logical, 2.0f);
    // assert
    EXPECT_EQ(metrics.logical_size, logical);
}

TEST(WindowMetrics, FromLogicalDerivesThePixelSize) {
    // arrange, act
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{800.0f, 600.0f}, 2.0f);
    // assert
    EXPECT_FLOAT_EQ(metrics.pixel_size.width, 1600.0f);
    EXPECT_FLOAT_EQ(metrics.pixel_size.height, 1200.0f);
}

TEST(WindowMetrics, FromLogicalKeepsTheScaleFactor) {
    // arrange, act
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{100.0f, 100.0f}, 3.0f);
    // assert
    EXPECT_FLOAT_EQ(metrics.scale_factor, 3.0f);
}

TEST(WindowMetrics, ARetinaScaleDoublesThePixelSize) {
    // arrange, act
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{400.0f, 300.0f}, 2.0f);
    // assert
    EXPECT_EQ(metrics.pixel_size, (Size{800.0f, 600.0f}));
}

TEST(WindowMetrics, APositiveSizeAtScaleOneIsValid) {
    // arrange, act
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{640.0f, 480.0f}, 1.0f);
    // assert
    EXPECT_TRUE(metrics.valid());
}

TEST(WindowMetrics, AnEmptyLogicalSizeIsInvalid) {
    // arrange, act
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{0.0f, 480.0f}, 1.0f);
    // assert
    EXPECT_FALSE(metrics.valid());
}

TEST(WindowMetrics, ANonPositiveScaleIsInvalid) {
    // arrange, act
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{640.0f, 480.0f}, 0.0f);
    // assert
    EXPECT_FALSE(metrics.valid());
}

TEST(WindowMetrics, AnEmptyPixelSizeIsInvalid) {
    // arrange
    WindowMetrics metrics = WindowMetrics::from_logical(Size{640.0f, 480.0f}, 1.0f);
    metrics.pixel_size = Size{0.0f, 0.0f};
    // act, assert
    EXPECT_FALSE(metrics.valid());
}

TEST(WindowMetrics, EqualityComparesEveryField) {
    // arrange
    const WindowMetrics first = WindowMetrics::from_logical(Size{640.0f, 480.0f}, 2.0f);
    const WindowMetrics same = WindowMetrics::from_logical(Size{640.0f, 480.0f}, 2.0f);
    const WindowMetrics other = WindowMetrics::from_logical(Size{640.0f, 480.0f}, 1.0f);
    // act, assert
    EXPECT_EQ(first, same);
    EXPECT_NE(first, other);
}

TEST(WindowHandle, DefaultIsInvalid) {
    // arrange, act
    const WindowHandle handle;
    // assert
    EXPECT_FALSE(handle.valid());
}

TEST(WindowHandle, DefaultCarriesNoIdentifier) {
    // arrange, act
    const WindowHandle handle;
    // assert
    EXPECT_EQ(handle.id(), 0u);
}

TEST(WindowHandle, EqualityComparesTheIdentifier) {
    // arrange
    const WindowHandle first = WindowHandle::from_id(7u);
    // act
    const WindowHandle same = WindowHandle::from_id(7u);
    const WindowHandle other = WindowHandle::from_id(8u);
    // assert
    EXPECT_EQ(first, same);
    EXPECT_NE(first, other);
}

TEST(WindowHandle, TheIdentifierSurvivesCopies) {
    // arrange
    const WindowHandle original = WindowHandle::from_id(12u);
    // act
    const WindowHandle copied = original;
    // assert
    EXPECT_EQ(copied.id(), 12u);
}

TEST(WindowRegistry, StartsWithNoWindows) {
    // arrange, act
    WindowRegistry registry;
    // assert
    EXPECT_EQ(registry.size(), 0u);
}

TEST(WindowRegistry, CreatingAWindowRegistersIt) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    // act
    const WindowHandle handle = registry.create(WindowOptions{});
    // assert
    EXPECT_TRUE(handle.valid());
    EXPECT_EQ(registry.size(), 1u);
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, ARefusedFactoryRegistersNoWindow) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return nullptr; });
    // act
    const WindowHandle handle = registry.create(WindowOptions{});
    // assert
    EXPECT_FALSE(handle.valid());
    EXPECT_EQ(registry.size(), 0u);
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, AVisibleWindowIsShownOnCreation) {
    // arrange
    WindowRegistry registry;
    WindowOptions options;
    options.visible = true;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    // act
    const WindowHandle handle = registry.create(options);
    // assert
    EXPECT_TRUE(registry.find(handle)->visible());
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, AHiddenWindowIsNotShownOnCreation) {
    // arrange
    WindowRegistry registry;
    WindowOptions options;
    options.visible = false;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    // act
    const WindowHandle handle = registry.create(options);
    // assert
    EXPECT_FALSE(registry.find(handle)->visible());
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, TheHookRunsBeforeTheWindowIsShown) {
    // arrange the double raises a resize from its show, which is what a platform may do while presenting (§5.3)
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    bool bound = false;
    bool bound_before_the_event = false;
    // act
    const WindowHandle handle = registry.create(WindowOptions{}, [&bound, &bound_before_the_event](Window& created) {
        // the hook runs while the window is registered and still off screen, so a handler is in place (§5.3)
        bound = true;
        created.set_resize_handler([&bound, &bound_before_the_event](const WindowMetrics&) { bound_before_the_event = bound; });
    });
    // assert the binding saw the event the show raised, which proves it ran first (§5.3)
    EXPECT_TRUE(bound);
    EXPECT_TRUE(bound_before_the_event);
    EXPECT_TRUE(registry.find(handle)->visible());
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, ARefusedWindowRunsNoHook) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return nullptr; });
    bool called = false;
    // act
    const WindowHandle handle = registry.create(WindowOptions{}, [&called](Window&) { called = true; });
    // assert a refused option set never reaches the hook, because there is no window to bind (§5.1)
    EXPECT_FALSE(called);
    EXPECT_FALSE(handle.valid());
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, TwoCreatedWindowsGetDistinctIdentifiers) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    // act
    const WindowHandle first = registry.create(WindowOptions{});
    const WindowHandle second = registry.create(WindowOptions{});
    // assert
    EXPECT_NE(first.id(), second.id());
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, ARegisteredWindowResolvesToItsEntry) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    // act
    const WindowHandle handle = registry.create(WindowOptions{});
    Window* found = registry.find(handle);
    // assert
    EXPECT_NE(found, nullptr);
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, AnInvalidHandleResolvesToNothing) {
    // arrange, act
    WindowRegistry registry;
    // act
    Window* found = registry.find(WindowHandle{});
    // assert
    EXPECT_EQ(found, nullptr);
}

TEST(WindowRegistry, AStaleIdentifierResolvesToNothing) {
    // arrange
    WindowRegistry registry;
    // act
    Window* found = registry.find(WindowHandle::from_id(99u));
    // assert
    EXPECT_EQ(found, nullptr);
}

TEST(WindowRegistry, TheReadingLookupResolvesTheSameWindow) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    // act
    const WindowHandle handle = registry.create(WindowOptions{});
    const WindowRegistry& reading = registry;
    const Window* found = reading.find(handle);
    // assert
    EXPECT_NE(found, nullptr);
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, ARegisteredWindowIsAlive) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    // act
    const WindowHandle handle = registry.create(WindowOptions{});
    // assert
    EXPECT_TRUE(registry.alive(handle));
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, DestroyingAWindowStopsResolvingIt) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    const WindowHandle handle = registry.create(WindowOptions{});
    // act
    registry.destroy(handle);
    // assert
    EXPECT_EQ(registry.find(handle), nullptr);
    EXPECT_FALSE(registry.alive(handle));
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, AStaleHandleIsNeverReusedForANewWindow) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    const WindowHandle first = registry.create(WindowOptions{});
    registry.destroy(first);
    // act
    const WindowHandle second = registry.create(WindowOptions{});
    // assert
    EXPECT_NE(second.id(), first.id());
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, DestroyingAStaleWindowReportsFailure) {
    // arrange
    WindowRegistry registry;
    // act
    const bool destroyed = registry.destroy(WindowHandle{});
    // assert
    EXPECT_FALSE(destroyed);
}

TEST(WindowRegistry, DestroyedWindowsAreNotCounted) {
    // arrange
    WindowRegistry registry;
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    const WindowHandle first = registry.create(WindowOptions{});
    const WindowHandle second = registry.create(WindowOptions{});
    EXPECT_NE(second.id(), first.id());
    // act
    registry.destroy(first);
    // assert
    EXPECT_EQ(registry.size(), 1u);
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, DestroyAllClosesEveryWindow) {
    // arrange
    WindowRegistry registry;
    auto closes = std::make_shared<int>(0);
    std::shared_ptr<int> observed = closes;
    set_platform_window_factory([closes](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(closes); });
    const WindowHandle first = registry.create(WindowOptions{});
    const WindowHandle second = registry.create(WindowOptions{});
    EXPECT_NE(first.id(), second.id());
    EXPECT_EQ(registry.size(), 2u);
    // act
    registry.destroy_all();
    // assert
    EXPECT_EQ(*observed, 2);
    EXPECT_EQ(registry.size(), 0u);
    set_platform_window_factory(nullptr);
}

TEST(WindowRegistry, AdoptingAWindowRegistersIt) {
    // arrange
    WindowRegistry registry;
    auto window = std::make_unique<Window>(WindowHandle::from_id(4u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act
    const WindowHandle handle = registry.adopt(std::move(window));
    // assert
    EXPECT_EQ(handle.id(), 4u);
    EXPECT_EQ(registry.size(), 1u);
}

TEST(WindowRegistry, AdoptingNothingRegistersNothing) {
    // arrange
    WindowRegistry registry;
    // act
    const WindowHandle handle = registry.adopt(nullptr);
    // assert
    EXPECT_FALSE(handle.valid());
    EXPECT_EQ(registry.size(), 0u);
}

TEST(WindowRegistry, AnAdoptedWindowKeepsItsOwnIdentifier) {
    // arrange
    WindowRegistry registry;
    auto window = std::make_unique<Window>(WindowHandle::from_id(9u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act
    const WindowHandle handle = registry.adopt(std::move(window));
    Window* found = registry.find(handle);
    // assert
    EXPECT_NE(found, nullptr);
    EXPECT_EQ(found->handle().id(), 9u);
}

TEST(Window, ConstructionSeedsTheMetricsFromThePlatform) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    native->reported = WindowMetrics::from_logical(Size{320.0f, 240.0f}, 2.0f);
    // act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // assert
    EXPECT_EQ(window.metrics(), WindowMetrics::from_logical(Size{320.0f, 240.0f}, 2.0f));
}

TEST(Window, AWindowWithANativeWindowIsAlive) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // assert
    EXPECT_TRUE(window.alive());
}

TEST(Window, ANativeWindowThatDrawsItsOwnShadowReservesNoPopupInset) {
    // arrange a window whose platform keeps the default inset (§5.2)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act assert the default is no inset, which a window server with a shadow leaves (§5.2)
    EXPECT_FLOAT_EQ(window.popup_shadow_inset(), 0.0f);
}

TEST(Window, AWindowWithoutANativeWindowIsNotAlive) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // assert
    EXPECT_FALSE(window.alive());
}

TEST(Window, AWindowWithoutAPlatformReservesNoPopupInset) {
    // arrange, act a window the platform refused, which no popup can hang from (§5.2)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // assert no cast margin is reserved, because nothing would draw it (§5.2)
    EXPECT_FLOAT_EQ(window.popup_shadow_inset(), 0.0f);
}

TEST(Window, ConstructionKeepsTheHandleItWasGiven) {
    // arrange, act
    const Window window(WindowHandle::from_id(5u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // assert
    EXPECT_EQ(window.handle().id(), 5u);
}

TEST(Window, ConstructionKeepsTheOptionsItWasGiven) {
    // arrange
    WindowOptions options;
    options.title = "kept";
    // act
    const Window window(WindowHandle::from_id(1u), options, std::make_unique<TestPlatformWindow>());
    // assert
    EXPECT_EQ(window.options().title, "kept");
}

TEST(Window, DestructionDetachesTheListener) {
    // arrange the double dies with the window, so it reports the detach through a flag this test holds
    auto detached = std::make_shared<bool>(false);
    std::shared_ptr<bool> observed = detached;
    {
        Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>(detached));
        EXPECT_FALSE(*observed);
    }
    // act, assert
    EXPECT_TRUE(*observed);
}

TEST(Window, ConstructionAttachesTheListenerToTheNativeWindow) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* platform = native.get();
    // act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // assert
    EXPECT_EQ(platform->listener, &window);
}

TEST(Window, ShowingPutsTheNativeWindowOnScreen) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // act
    window.show();
    // assert
    EXPECT_TRUE(window.visible());
    EXPECT_EQ(observed->show_count, 1u);
}

TEST(Window, HidingTakesTheNativeWindowOffScreen) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    window.show();
    // act
    window.hide();
    // assert
    EXPECT_FALSE(window.visible());
    EXPECT_EQ(observed->hide_count, 1u);
}

TEST(Window, ShowingWithoutANativeWindowDoesNothing) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // act
    window.show();
    // assert
    EXPECT_FALSE(window.visible());
}

TEST(Window, SettingTheTitleReachesTheNativeWindow) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // act
    window.set_title("renamed");
    // assert
    EXPECT_EQ(observed->title, "renamed");
}

TEST(Window, SettingTheTitleWithoutANativeWindowDoesNothing) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // act
    window.set_title("renamed");
    // assert
    EXPECT_TRUE(window.visible() == false);
}

TEST(Window, SettingTheSizeReachesTheNativeWindow) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // act
    window.set_size(Size{1024.0f, 768.0f});
    // assert
    EXPECT_EQ(observed->requested_size, (Size{1024.0f, 768.0f}));
}

TEST(Window, RequestingAFrameReachesTheNativeWindow) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // act
    window.request_frame();
    // assert
    EXPECT_EQ(observed->frame_requests, 1u);
}

TEST(Window, RequestingAFrameWithoutANativeWindowDoesNothing) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // act
    window.request_frame();
    // assert
    EXPECT_TRUE(window.visible() == false);
}

TEST(Window, TheNativeHandleIsOpaqueAndForwarded) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    // act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // assert
    EXPECT_TRUE(window.native_handle().valid());
}

TEST(Window, AWindowWithoutANativeWindowHandsOutTheInvalidHandle) {
    // arrange, act
    const Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // assert
    EXPECT_FALSE(window.native_handle().valid());
}

TEST(Window, ClosingClosesTheNativeWindow) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    window.show();
    // act
    window.close();
    // assert
    EXPECT_TRUE(observed->was_closed);
    EXPECT_FALSE(window.visible());
}

TEST(Window, ClosingClearsAPendingClose) {
    // arrange
    auto native = std::make_unique<TestPlatformWindow>();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    window.set_close_handler([] { return false; });
    window.on_platform_close_request();
    ASSERT_TRUE(window.close_pending());
    // act
    window.close();
    // assert
    EXPECT_FALSE(window.close_pending());
}

TEST(Window, AWindowStartsWithNoPendingClose) {
    // arrange, act
    const Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // assert
    EXPECT_FALSE(window.close_pending());
}

TEST(Window, AResizeUpdatesTheCachedMetrics) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act
    const WindowMetrics resized = WindowMetrics::from_logical(Size{1024.0f, 768.0f}, 2.0f);
    window.on_platform_resize(resized);
    // assert
    EXPECT_EQ(window.metrics(), resized);
}

TEST(Window, AResizeReachesTheResizeHandler) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    WindowMetrics seen;
    bool called = false;
    window.set_resize_handler([&seen, &called](const WindowMetrics& metrics) {
        seen = metrics;
        called = true;
    });
    const WindowMetrics resized = WindowMetrics::from_logical(Size{320.0f, 240.0f}, 1.0f);
    // act
    window.on_platform_resize(resized);
    // assert
    EXPECT_TRUE(called);
    EXPECT_EQ(seen, resized);
}

TEST(Window, AResizeWithoutAHandlerStillUpdatesTheMetrics) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    const WindowMetrics resized = WindowMetrics::from_logical(Size{320.0f, 240.0f}, 1.0f);
    // act
    window.on_platform_resize(resized);
    // assert
    EXPECT_EQ(window.metrics(), resized);
}

TEST(Window, AnEventReachesTheInputHandler) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    Event seen{.kind = EventKind::KeyDown, .key = Key::Escape};
    bool called = false;
    window.set_input_handler([&seen, &called](const Event& event) {
        seen = event;
        called = true;
    });
    Event raised{.kind = EventKind::KeyDown, .key = Key::Tab};
    raised.modifiers.shift = true;
    // act
    window.on_platform_event(raised);
    // assert the platform event is forwarded verbatim, so the handler sees the modifiers (§8.3)
    EXPECT_TRUE(called);
    EXPECT_EQ(seen.kind, raised.kind);
    EXPECT_EQ(seen.key, raised.key);
    EXPECT_TRUE(seen.modifiers.shift);
}

TEST(Window, AnEventWithoutAnInputHandlerIsDropped) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    Event event{.kind = EventKind::PointerDown, .position = Point{10.0f, 10.0f}};
    // act
    window.on_platform_event(event);
    // assert the forward is a no op without a handler, which is the quiet default of §8.3
    EXPECT_FALSE(event.handled);
}

TEST(Window, APlatformFocusLossReachesTheFocusLostHandler) {
    // arrange a window that cancels its drag when key status leaves (§8.3)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    bool called = false;
    window.set_focus_lost_handler([&called] { called = true; });
    // act
    window.on_platform_focus_lost();
    // assert the platform report reached the handler, because the drag it owns has no release left (§8.3)
    EXPECT_TRUE(called);
}

TEST(Window, APlatformFocusGainReachesTheFocusGainedHandler) {
    // arrange a window that restores its cue when key status returns (§8.3)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    bool called = false;
    window.set_focus_gained_handler([&called] { called = true; });
    // act
    window.on_platform_focus_gained();
    // assert the platform report reached the handler, because the cue it hid belongs to it (§8.3)
    EXPECT_TRUE(called);
}

TEST(Window, APlatformPointerExitReachesThePointerExitedHandler) {
    // arrange a window that ends its hover when the pointer leaves it (§8.3)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    bool called = false;
    window.set_pointer_exited_handler([&called] { called = true; });
    // act
    window.on_platform_pointer_exited();
    // assert the departure reached the handler, because no move follows it to end the hover instead (§8.3)
    EXPECT_TRUE(called);
}

TEST(Window, APointerExitWithoutAHandlerIsANoOp) {
    // arrange a window with no hover handler, which a hand drawn window may keep (§8.3)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act
    window.on_platform_pointer_exited();
    // assert the forward is a no op without a handler, which is the quiet default of §8.3
    EXPECT_TRUE(window.alive());
}

TEST(Window, AHideReachesTheHiddenHandlerBeforeTheNativeWindow) {
    // arrange a window whose handler cancels the drag while the tree is still alive (§8.3)
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    bool called = false;
    bool native_hidden_first = false;
    window.set_hidden_handler([&called, &native_hidden_first, observed] {
        called = true;
        native_hidden_first = observed->hide_count > 0;
    });
    // act
    window.hide();
    // assert the handler ran before the native hide, so the captured node was still reachable (§8.3)
    EXPECT_TRUE(called);
    EXPECT_FALSE(native_hidden_first);
    EXPECT_EQ(observed->hide_count, 1u);
    EXPECT_FALSE(window.visible());
}

TEST(Window, AShowReachesTheShownHandlerOncePerAppearance) {
    // arrange a window that repaints the surface it returned to screen (§6.1)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    std::size_t called = 0;
    window.set_shown_handler([&called] { called++; });
    // act the window is shown twice, which the second call changes nothing about (§5.1)
    window.show();
    window.show();
    // assert one appearance raised one repaint, because an already visible surface kept its content (§6.1)
    EXPECT_EQ(called, 1u);
    EXPECT_TRUE(window.visible());
}

TEST(Window, AShowAfterAHideReachesTheShownHandlerAgain) {
    // arrange a window that left the screen, which dropped the content it had (§5.1)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    std::size_t called = 0;
    window.set_shown_handler([&called] { called++; });
    window.show();
    window.hide();
    // act the window returns to screen
    window.show();
    // assert the second appearance raised its own repaint, because nothing retained the previous frame (§6.1)
    EXPECT_EQ(called, 2u);
}

TEST(Window, ACloseRequestWithoutAHandlerIsGranted) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act
    const bool granted = window.on_platform_close_request();
    // assert
    EXPECT_TRUE(granted);
    EXPECT_FALSE(window.close_pending());
}

TEST(Window, AGrantedCloseLeavesNothingPending) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    window.set_close_handler([] { return true; });
    // act
    const bool granted = window.on_platform_close_request();
    // assert
    EXPECT_TRUE(granted);
    EXPECT_FALSE(window.close_pending());
}

TEST(Window, AVetoedCloseIsRefusedAndMarkedPending) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    window.set_close_handler([] { return false; });
    // act
    const bool granted = window.on_platform_close_request();
    // assert
    EXPECT_FALSE(granted);
    EXPECT_TRUE(window.close_pending());
}

TEST(Window, AVetoedCloseMayBeRetried) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    bool grant = false;
    window.set_close_handler([&grant] { return grant; });
    EXPECT_FALSE(window.on_platform_close_request());
    // act
    grant = true;
    const bool granted = window.on_platform_close_request();
    // assert
    EXPECT_TRUE(granted);
    EXPECT_FALSE(window.close_pending());
}

TEST(Window, ACloseRequestConsultsTheHandlerEveryTime) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    int consults = 0;
    window.set_close_handler([&consults] {
        consults++;
        return true;
    });
    // act
    window.on_platform_close_request();
    window.on_platform_close_request();
    // assert
    EXPECT_EQ(consults, 2);
}

TEST(Window, ReplacingTheCloseHandlerChangesTheNextVerdict) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    window.set_close_handler([] { return false; });
    // the veto is recorded, so the arrange step really has a pending close
    ASSERT_FALSE(window.on_platform_close_request());
    ASSERT_TRUE(window.close_pending());
    // act
    window.set_close_handler([] { return true; });
    const bool granted = window.on_platform_close_request();
    // assert
    EXPECT_TRUE(granted);
}

TEST(Window, AClosedNotificationReachesTheClosedHandler) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    int notifications = 0;
    window.set_closed_handler([&notifications] { notifications++; });
    // act
    window.on_platform_closed();
    // assert
    EXPECT_EQ(notifications, 1);
}

TEST(Window, AClosedNotificationClearsTheVisibilityRecord) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    window.show();
    ASSERT_TRUE(window.visible());
    // act
    window.on_platform_closed();
    // assert a window that closed is no longer on screen (§5.1)
    EXPECT_FALSE(window.visible());
}

TEST(Window, AClosedNotificationWithoutAHandlerIsDropped) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    window.on_platform_closed();
    // assert nothing crashes and the window reports itself gone (§5.1)
    EXPECT_FALSE(window.visible());
}

TEST(Window, AFrameworkCloseDoesNotRepeatTheClosedNotification) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    int notifications = 0;
    window.set_closed_handler([&notifications] { notifications++; });
    // act the platform double raises the closed notification synchronously from its close, like a real platform does
    window.close();
    // assert the framework initiated this close, so the teardown is already underway and the notification is not repeated (§5.2)
    EXPECT_EQ(notifications, 0);
    EXPECT_FALSE(window.visible());
}

TEST(Window, APlatformFrameReachesTheFrameHandler) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    int frames = 0;
    window.set_frame_handler([&frames] { frames++; });
    // act
    window.on_platform_frame();
    // assert
    EXPECT_EQ(frames, 1);
}

TEST(Window, APlatformFrameWithoutAHandlerDrawsNothing) {
    // arrange, act
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act
    window.on_platform_frame();
    // assert
    EXPECT_TRUE(window.visible() == false);
}

TEST(Window, EveryPlatformFrameReachesTheHandler) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    int frames = 0;
    window.set_frame_handler([&frames] { frames++; });
    // act
    window.on_platform_frame();
    window.on_platform_frame();
    window.on_platform_frame();
    // assert
    EXPECT_EQ(frames, 3);
}

TEST(PlatformWindowFactory, ACreateWithoutABackendBuildsNothing) {
    // arrange
    set_platform_window_factory(nullptr);
    // act, assert the uninstalled backend reports no window rather than a broken one (§5.3)
    EXPECT_EQ(PlatformWindow::create(WindowOptions{}), nullptr);
    EXPECT_FALSE(static_cast<bool>(platform_window_factory()));
}

TEST(Window, AWindowWithoutANativeWindowDropsEveryCall) {
    // arrange
    Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // act, assert every native call is a no operation rather than a crash (§5.1, §5.2)
    window.show();
    window.hide();
    window.set_title("albor");
    window.set_size(Size{10.0f, 20.0f});
    window.close();
    EXPECT_FALSE(window.alive());
}

TEST(Window, AnAppearanceChangeReachesTheAppearanceHandler) {
    // arrange a window over the double, because the listener the double holds is the platform raise path (§8.4)
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* platform = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    SystemAppearance received;
    window.set_appearance_handler([&received](const SystemAppearance& appearance) { received = appearance; });
    // act the platform raises a light scheme with its accent, which is what a flip produces (§8.4)
    const SystemAppearance changed{ColorScheme::Light, Color::rgb(1.0f, 0.0f, 0.0f)};
    platform->listener->on_platform_appearance_changed(changed);
    // assert the handler saw the appearance whole, which is what a theme follows (§8.4)
    EXPECT_TRUE(received == changed);
    // assert the window is the listener the raise reached, so the window owns the notification (§5.3)
    EXPECT_EQ(platform->listener, &window);
}

TEST(Window, AnAppearanceChangeWithoutAHandlerIsQuiet) {
    // arrange a window nobody listens through, which is the default application shape (§8.4)
    auto native = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* platform = native.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(native));
    // act, assert the raise survives a window without a handler, which is the quiet default (§8.4)
    platform->listener->on_platform_appearance_changed(SystemAppearance{ColorScheme::Light, Color::rgb(0.0f, 1.0f, 0.0f)});
    EXPECT_EQ(platform->listener, &window);
}

TEST(Window, TheAppearanceQueryComesFromThePlatform) {
    // arrange a window whose platform reports the portable default, because the double does not override it (§5.3)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::make_unique<TestPlatformWindow>());
    // act, assert the window hands the platform answer back, which is the authority rule (§5.3, §8.4)
    EXPECT_TRUE(window.system_appearance() == SystemAppearance{});
}

TEST(Window, AWindowWithoutANativeWindowReportsTheDefaultAppearance) {
    // arrange a window with no platform, which has no system to ask (§5.3)
    Window window(WindowHandle::from_id(1u), WindowOptions{}, nullptr);
    // act, assert the default appearance is what the query reports (§8.4)
    EXPECT_TRUE(window.system_appearance() == SystemAppearance{});
}

TEST(Window, ActivateForwardsToThePlatform) {
    // arrange a window over the double, which counts the activation (§5.1, §5.3)
    auto platform = std::make_unique<TestPlatformWindow>();
    TestPlatformWindow* observed = platform.get();
    Window window(WindowHandle::from_id(1u), WindowOptions{}, std::move(platform));
    // act
    window.activate();
    // assert the platform took the request and the window records that it is on screen (§5.1)
    EXPECT_EQ(observed->activations, 1u);
    EXPECT_TRUE(window.visible());
}

TEST(WindowRegistry, HandlesListsTheOpenWindowsInOrder) {
    // arrange a registry with two windows over the double (§5.2)
    set_platform_window_factory([](const WindowOptions&) -> std::unique_ptr<PlatformWindow> { return std::make_unique<TestPlatformWindow>(); });
    WindowRegistry registry;
    const WindowHandle first = registry.create(WindowOptions{});
    const WindowHandle second = registry.create(WindowOptions{});
    ASSERT_TRUE(first.valid());
    ASSERT_TRUE(second.valid());
    // act
    const std::vector<WindowHandle> open = registry.handles();
    // assert every open window is listed in creation order (§5.2)
    ASSERT_EQ(open.size(), 2U);
    EXPECT_EQ(open.at(0), first);
    EXPECT_EQ(open.at(1), second);
    // act a window is destroyed, which leaves a hole rather than a handle (§5.2)
    EXPECT_TRUE(registry.destroy(first));
    const std::vector<WindowHandle> after = registry.handles();
    // assert the hole is skipped and the survivor keeps its order (§5.2)
    ASSERT_EQ(after.size(), 1U);
    EXPECT_EQ(after.at(0), second);
    // cleanup
    set_platform_window_factory(nullptr);
}
