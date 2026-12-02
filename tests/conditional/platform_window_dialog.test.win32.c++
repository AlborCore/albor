// the win32 fixed frame: the native style a fixed dialog and a fixed normal window omit (§5.1, AD-16)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <memory>

#include <gtest/gtest.h>

#include "albor/platform/windows/platform_window.h"
#include "albor/window/window_options.h"

using namespace albor;

TEST(Win32DialogWindow, AFixedDialogOffersOnlyMoveAndClose) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = false;
    options.title = "albor-fixed-dialog";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_CAPTION, 0u);
    EXPECT_NE(style & WS_SYSMENU, 0u);
    EXPECT_EQ(style & WS_THICKFRAME, 0u);
    EXPECT_EQ(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_EQ(style & WS_MINIMIZEBOX, 0u);
}

TEST(Win32DialogWindow, AResizableDialogOffersResizeMinimizeAndMaximize) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.title = "albor-resizable-dialog";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_THICKFRAME, 0u);
    EXPECT_NE(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_NE(style & WS_MINIMIZEBOX, 0u);
}

TEST(Win32DialogWindow, AResizableNormalWindowOffersResizeAndMaximizeButNotMinimize) {
    // arrange
    WindowOptions options;
    options.title = "albor-resizable-normal";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_THICKFRAME, 0u);
    EXPECT_NE(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_EQ(style & WS_MINIMIZEBOX, 0u);
}

TEST(Win32DialogWindow, AFixedNormalWindowOffersOnlyMoveAndClose) {
    // arrange
    WindowOptions options;
    options.resizable = false;
    options.title = "albor-fixed-normal";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_SYSMENU, 0u);
    EXPECT_EQ(style & WS_THICKFRAME, 0u);
    EXPECT_EQ(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_EQ(style & WS_MINIMIZEBOX, 0u);
}
