#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "albor/automation/capture_worker.h"
#include "albor/automation/deferred_reply.h"
#include "albor/automation/png_writer.h"

using namespace albor::automation;

TEST(CaptureWorkerChecks, AnOwnedFrameIsEncodedOnTheWorker) {
    // arrange a noisy frame large enough that the encode cannot finish before the call returns (§6.1)
    const int width = 512;
    const int height = 512;
    std::vector<std::uint8_t> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4U);
    std::uint32_t state = 0x12345678U;
    for (std::uint8_t& byte : pixels) {
        // a linear congruential step gives bytes no deflate pass flattens, so the encode takes real work (§6.3)
        state = state * 1664525U + 1013904223U;
        // the high byte is the next pixel channel, which keeps the frame incompressible enough to observe (§6.3)
        byte = static_cast<std::uint8_t>(state >> 24);
    }
    // the direct dense encode is the bytes the worker must produce, because the level is deterministic (§6.1)
    const std::string dense = encode_png(width, height, pixels, PngCompression::Dense);
    // the fast encode shows the two levels produce different bytes for this frame, which the test distinguishes (§6.1)
    const std::string fast = encode_png(width, height, pixels, PngCompression::Fast);
    CaptureWorker worker;
    // act the frame is handed to the worker, which must return before the encode runs (§6.1, §10.3)
    const std::shared_ptr<DeferredReply> reply = worker.encode(CapturedFrame{.width = width, .height = height, .pixels = std::move(pixels)});
    // assert the caller holds a pending reply, because the encode is the worker's job rather than this call's (§6.1)
    ASSERT_NE(reply, nullptr);
    EXPECT_FALSE(reply->ready());
    // the deadline keeps a broken worker from hanging the suite (§2.2)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!reply->ready() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    // assert the worker finished the reply, which is what the transport polls for (§10.3)
    ASSERT_TRUE(reply->ready());
    const AutomationResult result = reply->take();
    ASSERT_TRUE(result.ok);
    EXPECT_EQ(result.kind, ValueKind::Image);
    ASSERT_GE(result.payload.size(), 8U);
    // assert the bytes open with the png signature, which no other kind would carry (§6.3)
    EXPECT_EQ(static_cast<std::uint8_t>(result.payload[0]), 0x89U);
    EXPECT_EQ(result.payload.substr(1, 3), "PNG");
    // assert the worker used the dense level, which is the bytes the direct dense encode produced (§6.1, §10.3)
    EXPECT_EQ(result.payload, dense);
    // assert this frame tells the two levels apart, so the equality above proves the dense path (§6.1)
    EXPECT_NE(dense, fast);
}

TEST(CaptureWorkerChecks, AFrameThatCannotBeEncodedIsRefused) {
    // arrange a frame whose extent disagrees with its bytes, which no encoder turns into a picture (§6.3)
    CaptureWorker worker;
    const std::shared_ptr<DeferredReply> reply = worker.encode(CapturedFrame{.width = 2, .height = 2, .pixels = {1, 2, 3, 4}});
    ASSERT_NE(reply, nullptr);
    // the deadline keeps a refusal that never lands from hanging the suite (§2.2)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!reply->ready() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    // act the refused reply is taken, which is the answer the transport delivers (§10.3)
    ASSERT_TRUE(reply->ready());
    const AutomationResult result = reply->take();
    // assert the refusal names the png, because an empty picture reads as a black one (§6.3)
    EXPECT_FALSE(result.ok);
    EXPECT_NE(result.error.find("png"), std::string::npos);
}
