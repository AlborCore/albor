// the win32 fixed frame: the native style a fixed dialog and a fixed normal window omit (§5.1, AD-16)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <cmath>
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

TEST(Win32DialogWindow, AFixedDialogStillAcceptsAProgrammaticResize) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = false;
    options.title = "albor-fixed-dialog-resize";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    platform->set_size(Size{300.0f, 180.0f});
    RECT client{};
    ASSERT_NE(GetClientRect(window, &client), 0);
    const UINT dpi = GetDpiForWindow(window);
    const float scale = dpi == 0 ? 1.0f : static_cast<float>(dpi) / 96.0f;
    EXPECT_EQ(client.right - client.left, static_cast<LONG>(std::lround(300.0f * scale)));
    EXPECT_EQ(client.bottom - client.top, static_cast<LONG>(std::lround(180.0f * scale)));
}

TEST(Win32DialogWindow, ADefaultDialogOffersOnlyClose) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.title = "albor-default-dialog";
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

TEST(Win32DialogWindow, AResizableDialogOffersResizeWithoutMinimizeOrMaximize) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = true;
    options.title = "albor-resizable-dialog";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_SYSMENU, 0u);
    EXPECT_NE(style & WS_THICKFRAME, 0u);
    EXPECT_EQ(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_EQ(style & WS_MINIMIZEBOX, 0u);
}

TEST(Win32DialogWindow, AResizableMaximizableDialogOffersMaximize) {
    // arrange
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.resizable = true;
    options.maximizable = true;
    options.title = "albor-maximizable-dialog";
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

TEST(Win32DialogWindow, ADefaultNormalWindowOffersResizeMinimizeAndMaximize) {
    // arrange
    WindowOptions options;
    options.title = "albor-normal";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_SYSMENU, 0u);
    EXPECT_NE(style & WS_THICKFRAME, 0u);
    EXPECT_NE(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_NE(style & WS_MINIMIZEBOX, 0u);
}

TEST(Win32DialogWindow, ANormalWindowCanDropMinimize) {
    // arrange
    WindowOptions options;
    options.minimizable = false;
    options.title = "albor-normal-no-minimize";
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

TEST(Win32DialogWindow, ANormalWindowCanDropMaximize) {
    // arrange
    WindowOptions options;
    options.maximizable = false;
    options.title = "albor-normal-no-maximize";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_THICKFRAME, 0u);
    EXPECT_EQ(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_NE(style & WS_MINIMIZEBOX, 0u);
}

TEST(Win32DialogWindow, ANonClosableWindowKeepsTheOtherActionsAndDropsClose) {
    // arrange
    WindowOptions options;
    options.closable = false;
    options.title = "albor-no-close";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_NE(style & WS_SYSMENU, 0u);
    EXPECT_NE(style & WS_THICKFRAME, 0u);
    EXPECT_NE(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_NE(style & WS_MINIMIZEBOX, 0u);
    // the close command leaves the system menu, which disables only the title-bar close action
    HMENU system_menu = GetSystemMenu(window, FALSE);
    ASSERT_NE(system_menu, nullptr);
    EXPECT_EQ(GetMenuState(system_menu, SC_CLOSE, MF_BYCOMMAND), static_cast<UINT>(-1));
    EXPECT_NE(GetMenuState(system_menu, SC_MOVE, MF_BYCOMMAND), static_cast<UINT>(-1));
    EXPECT_NE(GetMenuState(system_menu, SC_SIZE, MF_BYCOMMAND), static_cast<UINT>(-1));
    EXPECT_NE(GetMenuState(system_menu, SC_MINIMIZE, MF_BYCOMMAND), static_cast<UINT>(-1));
    EXPECT_NE(GetMenuState(system_menu, SC_MAXIMIZE, MF_BYCOMMAND), static_cast<UINT>(-1));
}

TEST(Win32DialogWindow, AFixedNormalWindowResolvesMinimizeAndMaximizeOff) {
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

TEST(Win32DialogWindow, AFixedDialogKeepsAnExplicitMinimize) {
    // arrange a fixed dialog that explicitly asks for minimize (§5.1)
    WindowOptions options;
    options.role = WindowRole::Dialog;
    options.minimizable = true;
    options.title = "albor-fixed-minimizable-dialog";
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
    EXPECT_NE(style & WS_MINIMIZEBOX, 0u);
}

TEST(Win32DialogWindow, AFixedNormalWindowKeepsAnExplicitMinimize) {
    // arrange
    WindowOptions options;
    options.resizable = false;
    options.minimizable = true;
    options.title = "albor-fixed-minimizable";
    options.size = Size{320.0f, 200.0f};
    // act
    const std::unique_ptr<Win32PlatformWindow> platform = Win32PlatformWindow::create(options);
    // assert
    ASSERT_NE(platform, nullptr);
    HWND window = static_cast<HWND>(const_cast<void*>(platform->native_handle().object()));
    ASSERT_NE(window, nullptr);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE));
    EXPECT_EQ(style & WS_THICKFRAME, 0u);
    EXPECT_EQ(style & WS_MAXIMIZEBOX, 0u);
    EXPECT_NE(style & WS_MINIMIZEBOX, 0u);
}
