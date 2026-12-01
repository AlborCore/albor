// the macos half of the application icon: the image appkit presents in the dock and switcher (§5.1, AD-16)

#import <AppKit/AppKit.h>

#include <cstdint>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include "albor/platform/macos/platform_window.h"
#include "albor/render/icon_set.h"
#include "albor/render/resource_factory.h"
#include "albor/window/window_options.h"

using namespace albor;

TEST(MacosWindowIcon, TheApplicationIconReachesTheDockImageAtTheLargestSize) {
    // arrange a 16 and a 48 pixel icon, which appkit presents as the application image (§5.1)
    ResourceFactory factory;
    const std::vector<std::uint8_t> small_pixels(16u * 16u * 4u, 0);
    const std::vector<std::uint8_t> large_pixels(48u * 48u * 4u, 0);
    const std::shared_ptr<const ImageResource> small = factory.create_image(16, 16, ImageFormat::RGBA8, small_pixels);
    const std::shared_ptr<const ImageResource> large = factory.create_image(48, 48, ImageFormat::RGBA8, large_pixels);
    ASSERT_NE(small, nullptr);
    ASSERT_NE(large, nullptr);
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{small, large});
    WindowOptions options;
    options.title = "icon-dock";
    options.size = albor::Size{200.0f, 200.0f};
    options.icon = icons;
    // act
    const std::unique_ptr<MacosPlatformWindow> platform = MacosPlatformWindow::create(options);
    // assert the largest image is the one the dock draws (§5.1)
    ASSERT_NE(platform, nullptr);
    NSImage* icon = [NSApplication sharedApplication].applicationIconImage;
    ASSERT_NE(icon, nil);
    EXPECT_EQ(static_cast<int>(icon.size.width), 48);
    EXPECT_EQ(static_cast<int>(icon.size.height), 48);
}

TEST(MacosWindowIcon, APopupIconDoesNotReplaceTheApplicationImage) {
    // arrange a normal window whose icon installs the process image (§5.1)
    ResourceFactory factory;
    const std::vector<std::uint8_t> normal_pixels(32u * 32u * 4u, 0);
    const std::shared_ptr<const ImageResource> normal_image = factory.create_image(32, 32, ImageFormat::RGBA8, normal_pixels);
    ASSERT_NE(normal_image, nullptr);
    const std::shared_ptr<const IconSet> normal_icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{normal_image});
    WindowOptions normal;
    normal.title = "icon-before-popup";
    normal.size = albor::Size{200.0f, 200.0f};
    normal.icon = normal_icons;
    const std::unique_ptr<MacosPlatformWindow> first = MacosPlatformWindow::create(normal);
    ASSERT_NE(first, nullptr);
    NSImage* before = [NSApplication sharedApplication].applicationIconImage;
    ASSERT_NE(before, nil);
    // act a popup names a different icon, which a borderless surface never shows (§5.1)
    const std::vector<std::uint8_t> popup_pixels(48u * 48u * 4u, 0);
    const std::shared_ptr<const ImageResource> popup_image = factory.create_image(48, 48, ImageFormat::RGBA8, popup_pixels);
    ASSERT_NE(popup_image, nullptr);
    const std::shared_ptr<const IconSet> popup_icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{popup_image});
    WindowOptions popup;
    popup.role = WindowRole::Popup;
    popup.title = "icon-popup";
    popup.size = albor::Size{120.0f, 80.0f};
    popup.icon = popup_icons;
    const std::unique_ptr<MacosPlatformWindow> panel = MacosPlatformWindow::create(popup);
    // assert the process image is untouched, because a popup carries no title bar (§5.1)
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ([NSApplication sharedApplication].applicationIconImage, before);
}

TEST(MacosWindowIcon, AWindowWithoutAnIconLeavesTheApplicationImageAlone) {
    // arrange an application icon installed by the first window (§5.1)
    ResourceFactory factory;
    const std::vector<std::uint8_t> pixels(16u * 16u * 4u, 0);
    const std::shared_ptr<const ImageResource> image = factory.create_image(16, 16, ImageFormat::RGBA8, pixels);
    ASSERT_NE(image, nullptr);
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{image});
    WindowOptions with_icon;
    with_icon.title = "icon-before-default";
    with_icon.size = albor::Size{200.0f, 200.0f};
    with_icon.icon = icons;
    const std::unique_ptr<MacosPlatformWindow> first = MacosPlatformWindow::create(with_icon);
    ASSERT_NE(first, nullptr);
    NSImage* before = [NSApplication sharedApplication].applicationIconImage;
    // act a window that names no icon is created (§5.1)
    WindowOptions without_icon;
    without_icon.title = "icon-default";
    without_icon.size = albor::Size{200.0f, 200.0f};
    const std::unique_ptr<MacosPlatformWindow> second = MacosPlatformWindow::create(without_icon);
    // assert
    ASSERT_NE(second, nullptr);
    EXPECT_EQ([NSApplication sharedApplication].applicationIconImage, before);
}

TEST(MacosWindowIcon, AnEmptyIconSetLeavesTheApplicationImageAlone) {
    // arrange an application icon installed by a normal window (§5.1)
    ResourceFactory factory;
    const std::vector<std::uint8_t> pixels(16u * 16u * 4u, 0);
    const std::shared_ptr<const ImageResource> image = factory.create_image(16, 16, ImageFormat::RGBA8, pixels);
    ASSERT_NE(image, nullptr);
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{image});
    WindowOptions with_icon;
    with_icon.title = "icon-before-empty-set";
    with_icon.size = albor::Size{200.0f, 200.0f};
    with_icon.icon = icons;
    const std::unique_ptr<MacosPlatformWindow> first = MacosPlatformWindow::create(with_icon);
    ASSERT_NE(first, nullptr);
    NSImage* before = [NSApplication sharedApplication].applicationIconImage;
    ASSERT_NE(before, nil);
    // act a window names an empty set, which carries no image (§5.1)
    WindowOptions empty;
    empty.title = "icon-empty-set";
    empty.size = albor::Size{200.0f, 200.0f};
    empty.icon = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{});
    const std::unique_ptr<MacosPlatformWindow> second = MacosPlatformWindow::create(empty);
    // assert
    ASSERT_NE(second, nullptr);
    EXPECT_EQ([NSApplication sharedApplication].applicationIconImage, before);
}
