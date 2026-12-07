// the win32 clipboard contract, which the platform suite proves against the native clipboard (§3.5, BDG-10)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include "albor/core/clipboard.h"
#include "albor/platform/windows/clipboard.h"

using namespace albor;

namespace
{
    // the installed clipboard factory is reset with the test, because the portable suites expect no platform (§3.5)
    class ClipboardInstall
    {
    public:
        ClipboardInstall() {
            // the win32 surface is installed over the portable factory, which is the platform selection (§3.5, AD-16)
            windows::install_windows_clipboard();
        }

        ~ClipboardInstall() {
            // the factory is cleared with the test, because the next suite installs its own double (§3.5)
            set_clipboard_factory(nullptr);
        }
    };
} // namespace

TEST(Win32Clipboard, StartsEmptyWhenReachable) {
    // arrange the installed win32 clipboard, which the process builds once (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act a clear leaves the surface carrying nothing, which the initial state reads (§3.5)
    clipboard->set_text("");
    // assert the installed surface is reachable and carries nothing after the clear (§3.5)
    EXPECT_TRUE(clipboard->ready());
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(Win32Clipboard, AsciiTextRoundTrips) {
    // arrange the installed clipboard over a cleared surface, which the copy replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // act
    clipboard->set_text("Albor plain text");
    // assert the copy is immediately readable through the same surface (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "Albor plain text");
}

TEST(Win32Clipboard, NonLatinTextRoundTrips) {
    // arrange the installed clipboard over a cleared surface, which the copy replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // act a copy of latin, japanese and greek bytes, which the conversion must not mangle (§3.5)
    clipboard->set_text("caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC");
    // assert the multibyte text survives both directions exactly (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC");
}

TEST(Win32Clipboard, EmojiSurrogatePairsRoundTrip) {
    // arrange the installed clipboard over a cleared surface, which the copy replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // act a copy of four byte utf8 sequences, which become utf16 surrogate pairs in the clipboard (§3.5)
    clipboard->set_text("Albor \xF0\x9F\x8E\xA8\xF0\x9F\xA7\xB5");
    // assert the emoji survives both directions exactly (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "Albor \xF0\x9F\x8E\xA8\xF0\x9F\xA7\xB5");
}

TEST(Win32Clipboard, MultilineTextIsPreserved) {
    // arrange the installed clipboard over a cleared surface, which the copy replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // act a copy of crlf, lf and tab bytes, which a line based conversion would rewrite (§3.5)
    clipboard->set_text("first\r\nsecond\nthird\tend");
    // assert every line break and tab survived the transfer byte for byte (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "first\r\nsecond\nthird\tend");
}

TEST(Win32Clipboard, AnEmbeddedNulRoundTrips) {
    // arrange the installed clipboard over a cleared surface, which the copy replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // the payload carries a nul in the middle, which a terminator based read would truncate (§3.5)
    const std::string payload("albor\0pasteboard", 16);
    // act
    clipboard->set_text(payload);
    // assert the bytes after the nul survived the read as well (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), payload);
}

TEST(Win32Clipboard, ALargeTextPayloadRoundTrips) {
    // arrange the installed clipboard over a cleared surface, which the copy replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // the payload is one mebibyte, which a bounded or truncated transfer would shorten (§3.5)
    std::string payload(1024 * 1024, 'x');
    // the ends differ from the body, so a shifted read is caught as well as a short one (§3.5)
    payload.front() = 'a';
    payload.back() = 'z';
    // act
    clipboard->set_text(payload);
    // assert the whole payload came back unchanged (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), payload);
}

TEST(Win32Clipboard, AnEmptyCopyClearsTheClipboard) {
    // arrange the installed clipboard carrying text from an earlier copy (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("before");
    ASSERT_TRUE(clipboard->has_text());
    // act
    clipboard->set_text("");
    // assert copying nothing leaves no text flavour for a paste to read (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(Win32Clipboard, AnOwnCopyIsImmediatelyReadable) {
    // arrange the installed clipboard over a cleared surface, which the copy replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // act the same surface copies and reads without a dispatch in between (§3.5)
    clipboard->set_text("own text");
    // assert the own copy is immediately readable, which is what a paste relies on (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "own text");
}

TEST(Win32Clipboard, HasTextMatchesAReadableCopy) {
    // arrange a reachable surface carrying no text, which the clear leaves (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    ASSERT_TRUE(clipboard->ready());
    clipboard->set_text("");
    // assert a reachable empty surface reports no text, which a paste checks first (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
    // act a copy through the same surface, which the readiness must not contradict (§3.5)
    clipboard->set_text("present");
    // assert the report follows what a paste can read, which the empty and carried states pin (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "present");
    EXPECT_EQ(clipboard->has_text(), clipboard->ready() && !clipboard->text().empty());
}

TEST(Win32Clipboard, ANonTextSelectionReportsNoText) {
    // arrange the installed clipboard over a cleared surface, which the private format replaces (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("");
    // a private format is registered, which no synthesizable text flavour belongs to (§3.5)
    const UINT format = RegisterClipboardFormatW(L"AlborClipboardOpaque");
    ASSERT_NE(format, 0u);
    // the opaque payload is allocated and written before the clipboard is opened (§3.5)
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, 4);
    ASSERT_NE(block, nullptr);
    auto* bytes = static_cast<char*>(GlobalLock(block));
    ASSERT_NE(bytes, nullptr);
    // the four bytes stand in for an image or any other non-text flavour (§3.5)
    (void)memcpy(bytes, "none", 4);
    (void)GlobalUnlock(block);
    // an open the test window refused frees the block, because the handover never runs (§3.5)
    if (OpenClipboard(GetDesktopWindow()) == FALSE) {
        GlobalFree(block);
        FAIL() << "the clipboard refused the test window";
    }
    // the clipboard is emptied before the private format is published, which replaces the surface (§3.5)
    const bool emptied = EmptyClipboard() != FALSE;
    // a handover that failed frees the block again, because the ownership never moved (§3.5)
    const bool published = emptied && SetClipboardData(format, block) != nullptr;
    if (!published)
        GlobalFree(block);
    // the clipboard is closed before the read, because one left open blocks the adapter (§3.5)
    CloseClipboard();
    // act the surface is asked for text, which the private format does not carry (§3.5)
    const bool carried = clipboard->has_text();
    const std::string text = clipboard->text();
    // assert a clipboard with no text flavour carries no text (§3.5)
    ASSERT_TRUE(emptied);
    ASSERT_TRUE(published);
    EXPECT_FALSE(carried);
    EXPECT_TRUE(text.empty());
}

TEST(Win32Clipboard, ATransientHolderDoesNotDropACopy) {
    // arrange the installed clipboard carrying text from an earlier copy (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("before");
    // the holder opens over another window, which contends exactly as a foreign application does (§3.5)
    std::atomic<bool> holding{false};
    std::atomic<bool> copying{false};
    std::thread holder([&holding, &copying] {
        // the holder opens the clipboard over the desktop window, which the adapter host cannot share (§3.5)
        const bool opened = OpenClipboard(GetDesktopWindow()) != FALSE;
        holding.store(opened);
        // a holder that could not open leaves the copy uncontended, which the test reports (§3.5)
        if (!opened)
            return;
        // the holder keeps the clipboard until the copy is started, which makes contention deterministic (§3.5)
        while (!copying.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        // the clipboard is released inside the retry budget, which is what makes the holder transient (§3.5)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        CloseClipboard();
    });
    // wait for the holder to open, which makes the copy contend (§3.5)
    for (int attempt = 0; attempt < 500 && !holding.load(); attempt++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool held = holding.load();
    // act the copy starts while the holder is still holding, which the retry must survive (§3.5)
    copying.store(true);
    clipboard->set_text("after");
    holder.join();
    // assert the copy was retried rather than dropped, which a transient holder must not cause (§3.5)
    ASSERT_TRUE(held);
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "after");
}

TEST(Win32Clipboard, AFreshAdapterReadsThePublishedCopy) {
    // arrange the installed clipboard carrying an own copy, which the process published (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("published");
    // act a second surface is built from the installed factory, which a control may hold (§3.5)
    const std::unique_ptr<Clipboard> fresh = create_clipboard();
    ASSERT_NE(fresh, nullptr);
    // the built surface is a second instance, which the cross-instance read is about (§3.5)
    EXPECT_NE(fresh.get(), clipboard);
    // assert the copy is process wide rather than instance local, which the real clipboard answers (§3.5)
    EXPECT_TRUE(fresh->has_text());
    EXPECT_EQ(fresh->text(), "published");
}

TEST(Win32Clipboard, APublishedCopyIsReadableFromAForeignWindow) {
    // arrange the installed clipboard carrying a copy, which the handover publishes (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("after");
    // act the clipboard is opened over another window, which a foreign application does (§3.5)
    ASSERT_NE(OpenClipboard(GetDesktopWindow()), FALSE);
    // the published block is what the foreign window reads, which the handover left unlocked (§3.5)
    const HGLOBAL block = static_cast<HGLOBAL>(GetClipboardData(CF_UNICODETEXT));
    // the units are locked while the copy is made, because a block published locked refuses (§3.5)
    const auto* units = block != nullptr ? static_cast<const wchar_t*>(GlobalLock(block)) : nullptr;
    // the block size caps the read, which a short block would make unsafe (§3.5)
    const std::size_t count = block != nullptr ? GlobalSize(block) / sizeof(wchar_t) : 0;
    // the units are copied before the block is released, which the close needs (§3.5)
    const bool readable = units != nullptr && count >= 5 && std::wstring(units, 5) == L"after";
    if (units != nullptr)
        (void)GlobalUnlock(block);
    // the clipboard is closed before the asserts, because one left open blocks the next test (§3.5)
    CloseClipboard();
    // assert the foreign window read the whole copy, which an unlocked handover guarantees (§3.5)
    ASSERT_NE(block, nullptr);
    EXPECT_TRUE(readable);
}

TEST(Win32Clipboard, ARefusedCopyLeavesTheClipboardIntact) {
    // arrange the installed clipboard carrying text from an earlier copy (§3.5)
    ClipboardInstall install;
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("before");
    ASSERT_TRUE(clipboard->has_text());
    // the holder opens over another window, which contends exactly as a foreign application does (§3.5)
    std::atomic<bool> holding{false};
    std::atomic<bool> release{false};
    std::thread holder([&holding, &release] {
        // the holder opens the clipboard over the desktop window, which the adapter host cannot share (§3.5)
        const bool opened = OpenClipboard(GetDesktopWindow()) != FALSE;
        holding.store(opened);
        // a holder that could not open leaves the copy uncontended, which the test reports (§3.5)
        if (!opened)
            return;
        // the clipboard is held until the refused copy returned, which a long transfer does (§3.5)
        while (!release.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        CloseClipboard();
    });
    // wait for the holder to open, which makes the copy contend (§3.5)
    for (int attempt = 0; attempt < 500 && !holding.load(); attempt++)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool held = holding.load();
    // act the copy exhausts its retries while the holder keeps the clipboard open (§3.5)
    clipboard->set_text("after");
    // the holder is released after the copy returned, which keeps the failure deterministic (§3.5)
    release.store(true);
    holder.join();
    // assert the refused copy left the previous text in place rather than clearing it (§3.5)
    ASSERT_TRUE(held);
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "before");
}
