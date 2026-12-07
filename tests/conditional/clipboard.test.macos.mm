// the macos clipboard contract, which the platform suite proves against the native pasteboard (§3.5, BDG-10)

#import <AppKit/AppKit.h>

#include <string>

#include <gtest/gtest.h>

#include "albor/core/clipboard.h"
#include "albor/platform/macos/clipboard.h"

using namespace albor;

namespace
{
    // the installed clipboard is reset with the test, because the portable suites expect no platform (§3.5)
    class ClipboardInstall
    {
    public:
        ClipboardInstall() {
            // the appkit surface is installed over the portable factory, which is the platform selection (§3.5)
            macos::install_macos_clipboard();
        }

        ~ClipboardInstall() {
            // the factory is cleared with the test, because the next suite installs its own double (§3.5)
            set_clipboard_factory(nullptr);
        }
    };
} // namespace

TEST(MacOSClipboard, StartsEmptyWhenReachable) {
    // arrange the installed clipboard and a cleared pasteboard, which the initial state reads (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    // act
    Clipboard* clipboard = process_clipboard();
    // assert the installed surface is reachable and carries nothing after a clear (§3.5)
    ASSERT_NE(clipboard, nullptr);
    EXPECT_TRUE(clipboard->ready());
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(MacOSClipboard, AsciiTextRoundTrips) {
    // arrange the installed clipboard over a cleared pasteboard, which the copy replaces (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act
    clipboard->set_text("Albor plain text");
    // assert the copy is immediately readable through the same surface (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "Albor plain text");
}

TEST(MacOSClipboard, NonLatinTextRoundTrips) {
    // arrange the installed clipboard over a cleared pasteboard, which the copy replaces (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act a copy of latin, japanese and greek bytes, which the conversion must not mangle (§3.5)
    clipboard->set_text("caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC");
    // assert the multibyte text survives both directions exactly (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xCE\x95\xCE\xBB\xCE\xBB\xCE\xB7\xCE\xBD\xCE\xB9\xCE\xBA\xCE\xAC");
}

TEST(MacOSClipboard, EmojiTextRoundTrips) {
    // arrange the installed clipboard over a cleared pasteboard, which the copy replaces (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act a copy of four byte utf8 sequences, which the conversion must not split (§3.5)
    clipboard->set_text("Albor \xF0\x9F\x8E\xA8\xF0\x9F\xA7\xB5");
    // assert the emoji survives both directions exactly (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "Albor \xF0\x9F\x8E\xA8\xF0\x9F\xA7\xB5");
}

TEST(MacOSClipboard, MultilineTextIsPreserved) {
    // arrange the installed clipboard over a cleared pasteboard, which the copy replaces (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act a copy of crlf, lf and tab bytes, which a line based conversion would rewrite (§3.5)
    clipboard->set_text("first\r\nsecond\nthird\tend");
    // assert every line break and tab survived the transfer byte for byte (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "first\r\nsecond\nthird\tend");
}

TEST(MacOSClipboard, AnEmbeddedNulRoundTrips) {
    // arrange the installed clipboard over a cleared pasteboard, which the copy replaces (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // the payload carries a nul in the middle, which a terminator based read would truncate (§3.5)
    const std::string payload("albor\0pasteboard", 16);
    // act
    clipboard->set_text(payload);
    // assert the bytes after the nul survived the read as well (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), payload);
}

TEST(MacOSClipboard, ALargeTextPayloadRoundTrips) {
    // arrange the installed clipboard over a cleared pasteboard, which the copy replaces (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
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

TEST(MacOSClipboard, AnEmptyCopyClearsThePasteboard) {
    // arrange the installed clipboard carrying text from an earlier copy (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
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

TEST(MacOSClipboard, AnOwnCopyIsImmediatelyReadable) {
    // arrange the installed clipboard over a cleared pasteboard, which the copy replaces (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act the same surface copies and reads without a dispatch in between (§3.5)
    clipboard->set_text("own text");
    // assert the own copy is immediately readable, which is what a paste relies on (§3.5)
    EXPECT_TRUE(clipboard->has_text());
    EXPECT_EQ(clipboard->text(), "own text");
}

TEST(MacOSClipboard, AnInvalidUtf8CopyLeavesThePasteboardEmpty) {
    // arrange the installed clipboard carrying text from an earlier copy (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    clipboard->set_text("before");
    ASSERT_TRUE(clipboard->has_text());
    // act a copy of bytes that are not utf8, which the string conversion refuses (§3.5)
    clipboard->set_text("\xFF\xFE");
    // assert the cleared pasteboard carries nothing after the refused conversion (§3.5)
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(MacOSClipboard, ANonStringFlavourReportsNoText) {
    // arrange the installed clipboard over a pasteboard that carries an image flavour only (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    ASSERT_NE(pasteboard, nil);
    [pasteboard clearContents];
    NSData* payload = [@"not text" dataUsingEncoding:NSUTF8StringEncoding];
    ASSERT_TRUE([pasteboard setData:payload forType:NSPasteboardTypePNG]);
    // act
    Clipboard* clipboard = process_clipboard();
    // assert a pasteboard with no string flavour carries no text (§3.5)
    ASSERT_NE(clipboard, nullptr);
    EXPECT_FALSE(clipboard->has_text());
    EXPECT_TRUE(clipboard->text().empty());
}

TEST(MacOSClipboard, TheCallsAgreeWithoutAPasteboard) {
    // arrange the installed clipboard over the general pasteboard, which a headless process may not reach (§3.5)
    ClipboardInstall install;
    NSPasteboard* pasteboard = [NSPasteboard generalPasteboard];
    // a reachable pasteboard is cleared first, so its empty state is the one the calls report (§3.5)
    if (pasteboard != nil)
        [pasteboard clearContents];
    Clipboard* clipboard = process_clipboard();
    ASSERT_NE(clipboard, nullptr);
    // act
    const bool ready = clipboard->ready();
    const bool carried = clipboard->has_text();
    const std::string text = clipboard->text();
    // assert an unreachable surface carries nothing and a reachable one answers for what it carries (§3.5)
    EXPECT_EQ(carried, ready && !text.empty());
}
