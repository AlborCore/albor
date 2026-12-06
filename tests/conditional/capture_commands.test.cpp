#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "albor/automation/automation_registry.h"
#include "albor/automation/capture_commands.h"
#include "albor/automation/deferred_reply.h"

using namespace albor::automation;

namespace
{
    // the encoder a test installs, which records the frame and leaves the reply for the test to complete (§6.1)
    class DeferredCaptureEncoder final : public CaptureEncoder
    {
    public:
        [[nodiscard]] std::shared_ptr<DeferredReply> encode(CapturedFrame frame) override {
            // the frame is kept, because the test asserts it moved to the worker (§6.1)
            m_frame = std::move(frame);
            // the reply is pending, which the test completes the way the worker would (§10.3)
            m_reply = std::make_shared<DeferredReply>();
            return m_reply;
        }

        // the frame the command handed over, which must carry the captured pixels (§6.1)
        CapturedFrame m_frame;

        // the reply the command returned, which the test completes (§10.3)
        std::shared_ptr<DeferredReply> m_reply;
    };

    // the encoder a test installs to fail the allocation, which the command boundary must refuse (§10.3)
    class ThrowingCaptureEncoder final : public CaptureEncoder
    {
    public:
        [[nodiscard]] std::shared_ptr<DeferredReply> encode(CapturedFrame) override { throw std::bad_alloc(); }
    };
} // namespace

TEST(CaptureCommands, EveryNameItPublishesIsTheOneItRegisters) {
    // arrange a source that answers a one pixel frame, which is what a dispatch needs (§6.3)
    AutomationRegistry registry;
    register_capture_commands(registry, [](bool) { return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}}; });
    // act every published name is permitted and dispatched, which is the pairing a host depends on (§10.3, AD-10)
    const std::vector<std::string> names = capture_command_names();
    ASSERT_EQ(names.size(), 1U);
    EXPECT_EQ(names.front(), "capture.screenshot");
    registry.allow(names.front());
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = names.front()});
    // assert the published name really runs, because a rename on one side alone would leave it unreachable (§10.3)
    EXPECT_TRUE(result.ok);
}

TEST(CaptureCommands, ACaptureWithNoSourceIsRefused) {
    // arrange a registry whose host supplied no window source, which is a build with no binding (§10.3)
    AutomationRegistry registry;
    register_capture_commands(registry, CaptureSnapshot{});
    registry.allow("capture.screenshot");
    // act and assert the refusal names the reason rather than answering empty (§10.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot"});
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.payload.empty());
    EXPECT_EQ(result.error, "the host supplied no capture source");
}

TEST(CaptureCommands, ACaptureWithoutPermissionNeverReachesTheSource) {
    // arrange a source that counts its reads, which is what a refused request must not touch (§10.3, AD-10)
    std::size_t reads = 0;
    AutomationRegistry registry;
    register_capture_commands(registry, [&reads](bool) {
        reads++;
        return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}};
    });
    // act the command is registered but not permitted, which is the state every host starts from (§10.3, AD-10)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot"});
    // assert the refusal happens before the read, because registration alone is not consent (§10.3, AD-10)
    EXPECT_FALSE(result.ok);
    EXPECT_EQ(result.error, "command not allowed: capture.screenshot");
    EXPECT_EQ(reads, 0U);
}

TEST(CaptureCommands, AWindowThatHasNotPresentedIsRefused) {
    // arrange a window whose read failed while its extent looked usable, which only the error branch can refuse (§6.3)
    AutomationRegistry registry;
    register_capture_commands(registry, [](bool) { return CapturedFrame{.error = "the window has not presented a frame yet", .width = 2, .height = 2, .pixels = std::vector<std::uint8_t>(16, 0)}; });
    registry.allow("capture.screenshot");
    // act and assert the refusal carries the stated reason, which keeps a black frame from passing as a capture (§6.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot"});
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.payload.empty());
    EXPECT_EQ(result.error, "the window has not presented a frame yet");
}

TEST(CaptureCommands, AFrameWhoseExtentDisagreesWithItsBytesIsRefused) {
    // arrange the three shapes a broken read can take, which no encoder turns into a picture (§6.3)
    const CapturedFrame frames[4] = {
        CapturedFrame{.width = 2, .height = 1},
        CapturedFrame{.width = 0, .height = 1, .pixels = {1, 2, 3, 4}},
        CapturedFrame{.width = 2, .height = 0, .pixels = {1, 2, 3, 4}},
        CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4, 5, 6, 7, 8}},
    };
    for (const CapturedFrame& frame : frames) {
        AutomationRegistry registry;
        register_capture_commands(registry, [frame](bool) { return frame; });
        registry.allow("capture.screenshot");
        // act and assert each shape is refused, because a header over the wrong bytes describes another picture (§6.3)
        const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot"});
        EXPECT_FALSE(result.ok);
        EXPECT_TRUE(result.payload.empty());
    }
}

TEST(CaptureCommands, ARawFrameCarriesItsHeaderAndBytes) {
    // arrange a three by two frame, whose stride and payload differ from its height and format (§6.3)
    AutomationRegistry registry;
    const std::vector<std::uint8_t> pixels = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24};
    register_capture_commands(registry, [pixels](bool) { return CapturedFrame{.width = 3, .height = 2, .pixels = pixels}; });
    registry.allow("capture.screenshot");
    // act the byte exact format is asked for, which a pixel comparison reads (§6.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"raw"}});
    // assert the answer is tagged as bytes, because a client must not read a raw frame as text (§6.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Binary);
    EXPECT_EQ(encode_result(result).substr(0, 10), "!ok binary");
    ASSERT_EQ(result.payload.size(), 24U + pixels.size());
    EXPECT_EQ(result.payload.substr(0, 8), "ALBRSHOT");
    EXPECT_EQ(result.payload.substr(8, 4), std::string("\x03\0\0\0", 4));
    EXPECT_EQ(result.payload.substr(12, 4), std::string("\x02\0\0\0", 4));
    EXPECT_EQ(result.payload.substr(16, 4), std::string("\x0c\0\0\0", 4));
    EXPECT_EQ(result.payload.substr(20, 4), std::string("\x01\0\0\0", 4));
    // assert the bytes follow verbatim, because the raw format is the one a pixel may be compared on (§6.3)
    for (std::size_t index = 0; index < pixels.size(); index++)
        EXPECT_EQ(static_cast<std::uint8_t>(result.payload[24U + index]), pixels[index]);
}

TEST(CaptureCommands, TheDefaultFormatIsAPicture) {
    // arrange a one pixel frame, which either encoder can describe (§6.3)
    AutomationRegistry registry;
    register_capture_commands(registry, [](bool) { return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}}; });
    registry.allow("capture.screenshot");
    // act a client names no format, which takes the default this layer fixed (§6.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot"});
    // assert the answer is an image whose bytes are a png, which is what a person opens (§6.3)
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Image);
    ASSERT_GT(result.payload.size(), 8U);
    EXPECT_EQ(static_cast<std::uint8_t>(result.payload[0]), 0x89U);
    EXPECT_EQ(result.payload.substr(1, 3), "PNG");
}

TEST(CaptureCommands, AnExplicitRawFormatIsAccepted) {
    // arrange a client that names the byte exact format rather than taking the default (§6.3)
    AutomationRegistry registry;
    register_capture_commands(registry, [](bool) { return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}}; });
    registry.allow("capture.screenshot");
    // act and assert the named form answers the same frame, because the default and the name agree (§6.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"raw"}});
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.payload.size(), 24U + 4U);
}

TEST(CaptureCommands, ThePopupFlagSelectsTheSourceTheCaptureReads) {
    // arrange a source that records which surface each capture named (§5.2, §10.3)
    bool popup = false;
    AutomationRegistry registry;
    register_capture_commands(registry, [&popup](bool requested) {
        popup = requested;
        return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}};
    });
    registry.allow("capture.screenshot");
    // act assert the default reads the main window, which a client that names no target takes (§10.3)
    EXPECT_TRUE(registry.dispatch(AutomationRequest{.command = "capture.screenshot"}).ok);
    EXPECT_FALSE(popup);
    // act assert the explicit target reads the popup surface (§5.2)
    EXPECT_TRUE(registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"png", "true"}}).ok);
    EXPECT_TRUE(popup);
    // act assert an explicit main target reads the main window again (§10.3)
    EXPECT_TRUE(registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"png", "false"}}).ok);
    EXPECT_FALSE(popup);
}

TEST(CaptureCommands, ALoneTargetFlagIsThePopupSelection) {
    // arrange a source that records the surface each capture named (§5.2, §10.3)
    bool popup = false;
    AutomationRegistry registry;
    register_capture_commands(registry, [&popup](bool requested) {
        popup = requested;
        return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}};
    });
    registry.allow("capture.screenshot");
    // act assert a positional popup flag reads the popup with the default format (§5.2)
    EXPECT_TRUE(registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"popup"}}).ok);
    EXPECT_TRUE(popup);
    // act assert a positional main flag reads the main window again (§10.3)
    EXPECT_TRUE(registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"main"}}).ok);
    EXPECT_FALSE(popup);
}

TEST(CaptureCommands, APngMovesTheFrameToTheEncoder) {
    // arrange a two by one frame and an encoder that keeps the reply pending (§6.1, §10.3)
    DeferredCaptureEncoder encoder;
    const std::vector<std::uint8_t> pixels = {1, 2, 3, 4, 5, 6, 7, 8};
    const std::uint8_t* frame_pixels = nullptr;
    AutomationRegistry registry;
    register_capture_commands(
        registry,
        [pixels, &frame_pixels](bool) {
            // the frame owns its own buffer, whose address the move must preserve (§6.1)
            CapturedFrame frame{.width = 2, .height = 1, .pixels = pixels};
            frame_pixels = frame.pixels.data();
            return frame;
        },
        &encoder);
    registry.allow("capture.screenshot");
    // act the default format is recorded, which hands the frame to the worker (§6.3, §10.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot"});
    // assert the answer waits on the worker, because the encode is its job (§6.1)
    ASSERT_TRUE(result.waiting());
    EXPECT_EQ(encoder.m_frame.width, 2);
    EXPECT_EQ(encoder.m_frame.height, 1);
    EXPECT_EQ(encoder.m_frame.pixels, pixels);
    // assert the worker received the frame's own buffer, because a copy would be the stall this issue removes (§6.1)
    EXPECT_EQ(encoder.m_frame.pixels.data(), frame_pixels);
    // act the worker completes the picture, which is the answer the client receives (§10.3)
    ASSERT_NE(encoder.m_reply, nullptr);
    encoder.m_reply->complete(AutomationResult::answered(ValueKind::Image, std::string("\x89PNG", 4)));
    // assert the completed reply carries the image, because the layer did not encode it inline (§6.3)
    ASSERT_TRUE(encoder.m_reply->ready());
    const AutomationResult completed = encoder.m_reply->take();
    EXPECT_TRUE(completed.ok);
    EXPECT_EQ(completed.kind, ValueKind::Image);
    EXPECT_EQ(completed.payload, std::string("\x89PNG", 4));
}

TEST(CaptureCommands, ARawFrameStaysSynchronousWithAnEncoder) {
    // arrange a one pixel frame and an encoder that must not see the exact byte format (§6.3)
    DeferredCaptureEncoder encoder;
    AutomationRegistry registry;
    register_capture_commands(registry, [](bool) { return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}}; }, &encoder);
    registry.allow("capture.screenshot");
    // act the raw format is asked for, which is a header and the bytes rather than a picture (§6.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"raw"}});
    // assert the bytes answer at once, because the encoder only owns the png path (§6.1, §6.3)
    ASSERT_TRUE(result.ok);
    EXPECT_FALSE(result.waiting());
    EXPECT_EQ(result.kind, ValueKind::Binary);
    EXPECT_EQ(result.payload.substr(0, 8), "ALBRSHOT");
    // assert the frame never reached the worker, because raw is not a picture (§10.3)
    EXPECT_EQ(encoder.m_frame.width, 0);
    EXPECT_EQ(encoder.m_reply, nullptr);
}

TEST(CaptureCommands, AnEncoderThatCannotAllocateIsRefused) {
    // arrange a frame the command can read and an encoder that cannot allocate its reply (§6.1)
    ThrowingCaptureEncoder encoder;
    AutomationRegistry registry;
    register_capture_commands(registry, [](bool) { return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}}; }, &encoder);
    registry.allow("capture.screenshot");
    // act the default format reaches the encoder, which throws the allocation failure (§10.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot"});
    // assert the command boundary turns it into a stated refusal rather than propagating (§10.3)
    EXPECT_FALSE(result.ok);
    EXPECT_FALSE(result.waiting());
    EXPECT_EQ(result.error, "the frame could not be captured: out of memory");
}

TEST(CaptureCommands, AFormatThisBuildDoesNotCarryIsRefused) {
    // arrange a client asking for a format the layer has no encoder for, beside a source that counts its reads (§6.3)
    std::size_t reads = 0;
    AutomationRegistry registry;
    register_capture_commands(registry, [&reads](bool) {
        reads++;
        return CapturedFrame{.width = 1, .height = 1, .pixels = {1, 2, 3, 4}};
    });
    registry.allow("capture.screenshot");
    // act and assert the request is refused rather than answered with bytes of another format (§6.3)
    const AutomationResult result = registry.dispatch(AutomationRequest{.command = "capture.screenshot", .arguments = {"tiff"}});
    EXPECT_FALSE(result.ok);
    EXPECT_TRUE(result.payload.empty());
    EXPECT_EQ(result.error, "the capture format is not available: tiff");
    // assert the refusal is decided before the window is read, which a bad request must not pay for (§10.3)
    EXPECT_EQ(reads, 0U);
}
