// the win32 half of the application icon: the per window WM_SETICON image and the taskbar identity (§5.1, AD-16)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <objbase.h>
#include <shobjidl_core.h>

#include <cstdint>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

#include "albor/platform/windows/platform_window.h"
#include "albor/render/icon_set.h"
#include "albor/render/resource_factory.h"
#include "albor/window/window_options.h"

using namespace albor;

TEST(Win32WindowIcon, TheWindowCarriesTheConfiguredBigAndSmallIcons) {
    // arrange a 16 and a 32 pixel icon, which the title bar and the switcher read (§5.1)
    ResourceFactory factory;
    const std::vector<std::uint8_t> small_pixels(16u * 16u * 4u, 0);
    std::vector<std::uint8_t> big_pixels(32u * 32u * 4u, 0);
    // the first pixel is premultiplied translucent, which the conversion must recover to straight bgra (§5.1)
    big_pixels[0] = 8;
    big_pixels[1] = 16;
    big_pixels[2] = 24;
    big_pixels[3] = 128;
    // the second pixel is opaque, so the unchanged channel path is covered too (§5.1)
    big_pixels[4] = 10;
    big_pixels[5] = 20;
    big_pixels[6] = 30;
    big_pixels[7] = 255;
    const std::shared_ptr<const ImageResource> small_image = factory.create_image(16, 16, ImageFormat::RGBA8, small_pixels);
    const std::shared_ptr<const ImageResource> big_image = factory.create_image(32, 32, ImageFormat::RGBA8, big_pixels);
    ASSERT_NE(small_image, nullptr);
    ASSERT_NE(big_image, nullptr);
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{small_image, big_image});
    WindowOptions options;
    options.title = "icon-shape";
    options.size = Size{200.0f, 200.0f};
    options.application_id = "org.albor.tests.icons";
    options.icon = icons;
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    HICON big = reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_BIG, 0));
    HICON small_handle = reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_SMALL, 0));
    ASSERT_NE(big, nullptr);
    ASSERT_NE(small_handle, nullptr);
    ICONINFO big_info{};
    ICONINFO small_info{};
    ASSERT_TRUE(GetIconInfo(big, &big_info));
    ASSERT_TRUE(GetIconInfo(small_handle, &small_info));
    BITMAP big_bitmap{};
    BITMAP small_bitmap{};
    ASSERT_NE(GetObject(big_info.hbmColor, sizeof big_bitmap, &big_bitmap), 0);
    ASSERT_NE(GetObject(small_info.hbmColor, sizeof small_bitmap, &small_bitmap), 0);
    EXPECT_EQ(big_bitmap.bmWidth, 32);
    EXPECT_EQ(small_bitmap.bmWidth, 16);
    // the top down dib starts at the first pixel, which the conversion wrote as straight bgr (§5.1)
    BITMAPINFO pixel_info{};
    pixel_info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    pixel_info.bmiHeader.biWidth = big_bitmap.bmWidth;
    pixel_info.bmiHeader.biHeight = -big_bitmap.bmHeight;
    pixel_info.bmiHeader.biPlanes = 1;
    pixel_info.bmiHeader.biBitCount = 32;
    pixel_info.bmiHeader.biCompression = BI_RGB;
    std::vector<std::uint8_t> big_bits(static_cast<std::size_t>(big_bitmap.bmWidth) * static_cast<std::size_t>(big_bitmap.bmHeight) * 4u, 0);
    HDC screen = GetDC(nullptr);
    ASSERT_NE(screen, nullptr);
    const int copied = GetDIBits(screen, big_info.hbmColor, 0, static_cast<UINT>(big_bitmap.bmHeight), big_bits.data(), &pixel_info, DIB_RGB_COLORS);
    ReleaseDC(nullptr, screen);
    ASSERT_EQ(copied, big_bitmap.bmHeight);
    EXPECT_EQ(big_bits[0], 48);
    EXPECT_EQ(big_bits[1], 32);
    EXPECT_EQ(big_bits[2], 16);
    EXPECT_EQ(big_bits[4], 30);
    EXPECT_EQ(big_bits[5], 20);
    EXPECT_EQ(big_bits[6], 10);
    EXPECT_EQ(big_bits[8], 0);
    EXPECT_EQ(big_bits[9], 0);
    EXPECT_EQ(big_bits[10], 0);
    DeleteObject(big_info.hbmColor);
    DeleteObject(big_info.hbmMask);
    DeleteObject(small_info.hbmColor);
    DeleteObject(small_info.hbmMask);
    // the process carries the identity a taskbar groups the window by (§5.3)
    PWSTR identity = nullptr;
    ASSERT_EQ(GetCurrentProcessExplicitAppUserModelID(&identity), S_OK);
    ASSERT_NE(identity, nullptr);
    EXPECT_STREQ(identity, L"org.albor.tests.icons");
    CoTaskMemFree(identity);
}

TEST(Win32WindowIcon, APopupIconIsNotInstalled) {
    // arrange a popup with an icon, which a borderless surface never shows (§5.1)
    ResourceFactory factory;
    const std::vector<std::uint8_t> pixels(32u * 32u * 4u, 0);
    const std::shared_ptr<const ImageResource> image = factory.create_image(32, 32, ImageFormat::RGBA8, pixels);
    ASSERT_NE(image, nullptr);
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{image});
    WindowOptions options;
    options.role = WindowRole::Popup;
    options.title = "icon-popup";
    options.size = Size{200.0f, 200.0f};
    options.icon = icons;
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_BIG, 0)), nullptr);
    EXPECT_EQ(reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_SMALL, 0)), nullptr);
}

TEST(Win32WindowIcon, AWindowWithoutAnIconKeepsTheClassDefault) {
    // arrange a window that names no icon, which leaves the shared class untouched (§5.1)
    WindowOptions options;
    options.title = "icon-default";
    options.size = Size{200.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_BIG, 0)), nullptr);
    EXPECT_EQ(reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_SMALL, 0)), nullptr);
}

TEST(Win32WindowIcon, AWindowWithAnEmptyIconSetKeepsTheClassDefault) {
    // arrange an empty set, which resolves to no image (§5.1)
    const std::shared_ptr<const IconSet> icons = std::make_shared<const IconSet>(std::vector<std::shared_ptr<const ImageResource>>{});
    WindowOptions options;
    options.title = "icon-empty-set";
    options.size = Size{200.0f, 200.0f};
    options.icon = icons;
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    EXPECT_EQ(reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_BIG, 0)), nullptr);
    EXPECT_EQ(reinterpret_cast<HICON>(SendMessageW(window, WM_GETICON, ICON_SMALL, 0)), nullptr);
}
