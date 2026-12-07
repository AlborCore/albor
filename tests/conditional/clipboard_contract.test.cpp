#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "albor/application/application.h"
#include "albor/core/clipboard.h"
#include "albor/core/geometry.h"
#include "albor/window/platform_window.h"
#include "albor/window/window_options.h"

#if defined(__APPLE__)
#include "albor/platform/macos/clipboard.h"
#elif defined(_WIN32)
#include "albor/platform/windows/clipboard.h"
#endif

using namespace albor;

TEST(PlatformClipboardContract, ReachesASurfaceOnADesktopSession) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // act the process surface is the one every control copies through (§3.5)
    Clipboard* clipboard = process_clipboard();
    // assert a desktop session reaches a surface, which the contract requires (§3.5)
    ASSERT_NE(clipboard, nullptr);
    EXPECT_TRUE(clipboard->ready());
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}

TEST(PlatformClipboardContract, InitialStateIsConsistent) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // the process surface is the one a field reads by default (§3.5)
    Clipboard* clipboard = process_clipboard();
    // a surface the session never installed has nothing to read, which the test reports (§3.5)
    ASSERT_NE(clipboard, nullptr);
    // act read what the surface carries before the suite copies anything (§3.5)
    const bool carries = clipboard->has_text();
    const std::string text = clipboard->text();
    // assert a surface that reports no text hands out none, which a paste relies on (§3.5)
    if (!carries)
        EXPECT_TRUE(text.empty());
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}

TEST(PlatformClipboardContract, AsciiTextRoundTrips) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // the process surface is the one a field copies through by default (§3.5)
    Clipboard* clipboard = process_clipboard();
    // a surface the session never installed cannot carry text, which the test reports (§3.5)
    ASSERT_NE(clipboard, nullptr);
    // the payload is plain ascii, which a conversion must not rewrite (§3.5)
    const std::string expected = "Albor plain text";
#if defined(__linux__)
    // the window takes focus, which authorizes the wayland copy the suite drives (§3.5)
    WindowOptions options;
    options.title = "albor-clipboard-contract-ascii";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // a window the compositor refused leaves no focus session to copy under (§3.5)
    ASSERT_NE(window, nullptr);
    window->show();
    // a window the compositor did not map cannot earn the serial a copy needs (§3.5)
    ASSERT_TRUE(window->visible());
    // the native loop dispatches the focus the copy needs, which the retry outlasts (§3.5)
    const PlatformEventLoopFactory& loop_factory = platform_event_loop_factory();
    // a host without a native loop cannot pump the focus the copy needs (§3.5)
    ASSERT_TRUE(static_cast<bool>(loop_factory));
    const std::unique_ptr<PlatformEventLoop> loop = loop_factory();
    // a loop the platform refused leaves the focus event undispatched (§3.5)
    ASSERT_NE(loop, nullptr);
    // the copy runs on each pump, which the focus serial gates (§3.5)
    int attempts = 0;
    std::string carried;
    loop->set_pump_handler([&] {
        // the payload is copied, which the focus session authorizes (§3.5)
        clipboard->set_text(expected);
        // the copy is read without a dispatch, which immediate means (§3.5)
        carried = clipboard->text();
        // the loop ends once the copy is readable or the retry budget is spent (§3.5)
        if (clipboard->has_text() || ++attempts > 600)
            loop->quit();
    });
    loop->start_frame_pacing();
    loop->run();
    loop->stop_frame_pacing();
    // assert the copy is immediately readable through the same surface (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(carried, expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
    window->close();
#else
    // act the copy replaces what the surface carried, which a cut and a copy both do (§3.5)
    clipboard->set_text(expected);
    // assert the copy is immediately readable through the same surface (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
#endif
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}

TEST(PlatformClipboardContract, AReplacingCopyOverwritesTheText) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // the process surface is the one a field copies through by default (§3.5)
    Clipboard* clipboard = process_clipboard();
    // a surface the session never installed cannot carry text, which the test reports (§3.5)
    ASSERT_NE(clipboard, nullptr);
    // the first payload is what the second copy replaces, which a copy of a new selection does (§3.5)
    const std::string first = "first";
    // the second payload is what the surface must carry after the replacement (§3.5)
    const std::string second = "second";
#if defined(__linux__)
    // the window takes focus, which authorizes the wayland copy the suite drives (§3.5)
    WindowOptions options;
    options.title = "albor-clipboard-contract-replace";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // a window the compositor refused leaves no focus session to copy under (§3.5)
    ASSERT_NE(window, nullptr);
    window->show();
    // a window the compositor did not map cannot earn the serial a copy needs (§3.5)
    ASSERT_TRUE(window->visible());
    // the native loop dispatches the focus the copy needs, which the retry outlasts (§3.5)
    const PlatformEventLoopFactory& loop_factory = platform_event_loop_factory();
    // a host without a native loop cannot pump the focus the copy needs (§3.5)
    ASSERT_TRUE(static_cast<bool>(loop_factory));
    const std::unique_ptr<PlatformEventLoop> loop = loop_factory();
    // a loop the platform refused leaves the focus event undispatched (§3.5)
    ASSERT_NE(loop, nullptr);
    // the replacement runs on each pump, which the focus serial gates (§3.5)
    int attempts = 0;
    std::string carried;
    bool replaced = false;
    loop->set_pump_handler([&] {
        // the first payload is copied, which the focus session authorizes (§3.5)
        clipboard->set_text(first);
        // the first copy is read, because the replacement is proven against text (§3.5)
        carried = clipboard->text();
        // the second payload replaces the first once the surface accepted it (§3.5)
        if (carried == first) {
            clipboard->set_text(second);
            carried = clipboard->text();
            replaced = carried == second;
        }
        // the loop ends once the replacement is proven or the retry budget is spent (§3.5)
        if (replaced || ++attempts > 600)
            loop->quit();
    });
    loop->start_frame_pacing();
    loop->run();
    loop->stop_frame_pacing();
    // assert the second copy replaced the first rather than appending to it (§3.5)
    EXPECT_TRUE(replaced);
    EXPECT_EQ(carried, second);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
    window->close();
#else
    // act the first copy fills the surface, which the second must replace (§3.5)
    clipboard->set_text(first);
    // a first copy the surface refused cannot be replaced, which the test reports (§3.5)
    ASSERT_TRUE(clipboard->has_text());
    ASSERT_EQ(clipboard->text(), first);
    // act the second copy replaces the first, which a copy never appends (§3.5)
    clipboard->set_text(second);
    // assert the surface carries only the second payload, which the contract requires (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), second);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
#endif
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}

TEST(PlatformClipboardContract, NonLatinTextRoundTrips) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // the process surface is the one a field copies through by default (§3.5)
    Clipboard* clipboard = process_clipboard();
    // a surface the session never installed cannot carry text, which the test reports (§3.5)
    ASSERT_NE(clipboard, nullptr);
    // the payload mixes latin accents, japanese and greek, which the conversion must not mangle (§3.5)
    const std::string expected = "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC";
#if defined(__linux__)
    // the window takes focus, which authorizes the wayland copy the suite drives (§3.5)
    WindowOptions options;
    options.title = "albor-clipboard-contract-non-latin";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // a window the compositor refused leaves no focus session to copy under (§3.5)
    ASSERT_NE(window, nullptr);
    window->show();
    // a window the compositor did not map cannot earn the serial a copy needs (§3.5)
    ASSERT_TRUE(window->visible());
    // the native loop dispatches the focus the copy needs, which the retry outlasts (§3.5)
    const PlatformEventLoopFactory& loop_factory = platform_event_loop_factory();
    // a host without a native loop cannot pump the focus the copy needs (§3.5)
    ASSERT_TRUE(static_cast<bool>(loop_factory));
    const std::unique_ptr<PlatformEventLoop> loop = loop_factory();
    // a loop the platform refused leaves the focus event undispatched (§3.5)
    ASSERT_NE(loop, nullptr);
    // the copy runs on each pump, which the focus serial gates (§3.5)
    int attempts = 0;
    std::string carried;
    loop->set_pump_handler([&] {
        // the multibyte payload is copied, which the focus session authorizes (§3.5)
        clipboard->set_text(expected);
        // the copy is read without a dispatch, which immediate means (§3.5)
        carried = clipboard->text();
        // the loop ends once the copy is readable or the retry budget is spent (§3.5)
        if (clipboard->has_text() || ++attempts > 600)
            loop->quit();
    });
    loop->start_frame_pacing();
    loop->run();
    loop->stop_frame_pacing();
    // assert the bytes survive both directions exactly, which the utf8 contract requires (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(carried, expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
    window->close();
#else
    // act the copy replaces what the surface carried, which a cut and a copy both do (§3.5)
    clipboard->set_text(expected);
    // assert the bytes survive both directions exactly, which the utf8 contract requires (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
#endif
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}

TEST(PlatformClipboardContract, MultilineTextIsPreserved) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // the process surface is the one a field copies through by default (§3.5)
    Clipboard* clipboard = process_clipboard();
    // a surface the session never installed cannot carry text, which the test reports (§3.5)
    ASSERT_NE(clipboard, nullptr);
    // the payload carries crlf, lf and tab bytes, which a line based conversion would rewrite (§3.5)
    const std::string expected = "first\r\nsecond\nthird\tend";
#if defined(__linux__)
    // the window takes focus, which authorizes the wayland copy the suite drives (§3.5)
    WindowOptions options;
    options.title = "albor-clipboard-contract-multiline";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // a window the compositor refused leaves no focus session to copy under (§3.5)
    ASSERT_NE(window, nullptr);
    window->show();
    // a window the compositor did not map cannot earn the serial a copy needs (§3.5)
    ASSERT_TRUE(window->visible());
    // the native loop dispatches the focus the copy needs, which the retry outlasts (§3.5)
    const PlatformEventLoopFactory& loop_factory = platform_event_loop_factory();
    // a host without a native loop cannot pump the focus the copy needs (§3.5)
    ASSERT_TRUE(static_cast<bool>(loop_factory));
    const std::unique_ptr<PlatformEventLoop> loop = loop_factory();
    // a loop the platform refused leaves the focus event undispatched (§3.5)
    ASSERT_NE(loop, nullptr);
    // the copy runs on each pump, which the focus serial gates (§3.5)
    int attempts = 0;
    std::string carried;
    loop->set_pump_handler([&] {
        // the multiline payload is copied, which the focus session authorizes (§3.5)
        clipboard->set_text(expected);
        // the copy is read without a dispatch, which immediate means (§3.5)
        carried = clipboard->text();
        // the loop ends once the copy is readable or the retry budget is spent (§3.5)
        if (clipboard->has_text() || ++attempts > 600)
            loop->quit();
    });
    loop->start_frame_pacing();
    loop->run();
    loop->stop_frame_pacing();
    // assert every line break and tab survived the transfer byte for byte (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(carried, expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
    window->close();
#else
    // act the copy replaces what the surface carried, which a cut and a copy both do (§3.5)
    clipboard->set_text(expected);
    // assert every line break and tab survived the transfer byte for byte (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
#endif
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}

TEST(PlatformClipboardContract, AnEmptyCopyClearsTheClipboard) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // the process surface is the one a field copies through by default (§3.5)
    Clipboard* clipboard = process_clipboard();
    // a surface the session never installed cannot carry text, which the test reports (§3.5)
    ASSERT_NE(clipboard, nullptr);
    // the seed is what the empty copy clears, which a cut of the whole value produces (§3.5)
    const std::string before = "before";
#if defined(__linux__)
    // the window takes focus, which authorizes the wayland copy the suite drives (§3.5)
    WindowOptions options;
    options.title = "albor-clipboard-contract-empty";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // a window the compositor refused leaves no focus session to copy under (§3.5)
    ASSERT_NE(window, nullptr);
    window->show();
    // a window the compositor did not map cannot earn the serial a copy needs (§3.5)
    ASSERT_TRUE(window->visible());
    // the native loop dispatches the focus the copy needs, which the retry outlasts (§3.5)
    const PlatformEventLoopFactory& loop_factory = platform_event_loop_factory();
    // a host without a native loop cannot pump the focus the copy needs (§3.5)
    ASSERT_TRUE(static_cast<bool>(loop_factory));
    const std::unique_ptr<PlatformEventLoop> loop = loop_factory();
    // a loop the platform refused leaves the focus event undispatched (§3.5)
    ASSERT_NE(loop, nullptr);
    // the seed and the clear run on successive pumps, which the focus serial gates (§3.5)
    int attempts = 0;
    bool seeded = false;
    bool cleared = false;
    loop->set_pump_handler([&] {
        // the surface is seeded first, because an empty copy is proven against text (§3.5)
        if (!seeded) {
            clipboard->set_text(before);
            seeded = clipboard->has_text();
        }
        else {
            // the empty copy replaces what the surface carried (§3.5)
            clipboard->set_text("");
            cleared = !clipboard->has_text() && clipboard->text().empty();
        }
        // the loop ends once the clear is proven or the retry budget is spent (§3.5)
        if (cleared || ++attempts > 600)
            loop->quit();
    });
    loop->start_frame_pacing();
    loop->run();
    loop->stop_frame_pacing();
    // assert the empty copy leaves no text for a paste to read (§3.5)
    EXPECT_TRUE(cleared);
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
    window->close();
#else
    // arrange the surface carrying text from the seed copy (§3.5)
    clipboard->set_text(before);
    // a seed the surface refused cannot be cleared, which the test reports (§3.5)
    ASSERT_TRUE(clipboard->has_text());
    // act the empty copy replaces what the surface carried (§3.5)
    clipboard->set_text("");
    // assert the empty copy leaves no text for a paste to read (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
#endif
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}

TEST(PlatformClipboardContract, AnOwnCopyIsImmediatelyReadable) {
#if defined(__APPLE__) || defined(_WIN32)
    // arrange the factory the suite found, which the test restores when it ends (§3.5)
    const ClipboardFactory previous = clipboard_factory();
#endif
#if defined(__APPLE__)
    // the appkit surface is installed, because the test binary links the adapter plain (§3.5)
    macos::install_macos_clipboard();
#elif defined(_WIN32)
    // the win32 surface is installed, because the test binary links the adapter plain (§3.5)
    windows::install_windows_clipboard();
#endif
    // the process surface is the one a field copies through by default (§3.5)
    Clipboard* clipboard = process_clipboard();
    // a surface the session never installed cannot carry text, which the test reports (§3.5)
    ASSERT_NE(clipboard, nullptr);
    // the payload is what the process copied itself, which the own read must return (§3.5)
    const std::string expected = "own clipboard text";
#if defined(__linux__)
    // the window takes focus, which authorizes the wayland copy the suite drives (§3.5)
    WindowOptions options;
    options.title = "albor-clipboard-contract-own";
    options.size = Size{160.0f, 96.0f};
    const std::unique_ptr<PlatformWindow> window = PlatformWindow::create(options);
    // a window the compositor refused leaves no focus session to copy under (§3.5)
    ASSERT_NE(window, nullptr);
    window->show();
    // a window the compositor did not map cannot earn the serial a copy needs (§3.5)
    ASSERT_TRUE(window->visible());
    // the native loop dispatches the focus the copy needs, which the retry outlasts (§3.5)
    const PlatformEventLoopFactory& loop_factory = platform_event_loop_factory();
    // a host without a native loop cannot pump the focus the copy needs (§3.5)
    ASSERT_TRUE(static_cast<bool>(loop_factory));
    const std::unique_ptr<PlatformEventLoop> loop = loop_factory();
    // a loop the platform refused leaves the focus event undispatched (§3.5)
    ASSERT_NE(loop, nullptr);
    // the copy and its read run in one pump, which is what immediate means (§3.5)
    int attempts = 0;
    std::string carried;
    loop->set_pump_handler([&] {
        // the own copy is set, which the focus session authorizes (§3.5)
        clipboard->set_text(expected);
        // the read follows the copy without a dispatch, which a paste does (§3.5)
        carried = clipboard->text();
        // the loop ends once the own copy is readable or the retry budget is spent (§3.5)
        if (carried == expected || ++attempts > 600)
            loop->quit();
    });
    loop->start_frame_pacing();
    loop->run();
    loop->stop_frame_pacing();
    // assert the own copy is immediately readable through the same process (§3.5)
    EXPECT_EQ(carried, expected);
    EXPECT_EQ(clipboard->text(), expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
    window->close();
#else
    // act the same surface copies and reads without a dispatch in between (§3.5)
    clipboard->set_text(expected);
    // assert the own copy is immediately readable through the same process (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), expected);
    // the surface is cleared, so the next suite starts from no selection (§3.5)
    clipboard->set_text("");
#endif
#if defined(__APPLE__) || defined(_WIN32)
    // the factory is restored, because the next suite installs its own surface (§3.5)
    set_clipboard_factory(previous);
#endif
}
