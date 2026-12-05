#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include <gtest/gtest.h>

#include "albor/automation/host/automation_host.h"
#include "albor/core/json.h"
#include "albor/core/paint.h"
#include "albor/render/render-software/software_renderer_backend.h"
#include "albor/render/render_context.h"
#include "albor/render/render_executor.h"
#include "albor/window/window_metrics.h"

using namespace albor;

namespace
{
    // open the named pipe the host published, which is the one endpoint a client connects to (§10.3)
    HANDLE connect_to(const std::filesystem::path& socket) {
        // the path the host published is the named pipe namespace, which CreateFile opens directly (§10.3)
        return ::CreateFileW(socket.wstring().c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    }

    // write one framed request, which the transport reads by newline (§10.3)
    void write_line(HANDLE client, std::string_view line) {
        // the newline is what makes a request a line, which is the only framing the transport uses (§10.3)
        std::string bytes(line);
        bytes.push_back('\n');
        // the whole request is small enough for one local write (§10.3)
        DWORD written = 0;
        (void)::WriteFile(client, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    }

    // read one reply, pumping the host while the pipe has nothing to hand over (§10.3)
    std::string read_line(automation::AutomationHost& host, HANDLE client) {
        // the deadline keeps a host that never answers from hanging the suite (§2.2)
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        std::string out;
        while (std::chrono::steady_clock::now() < deadline) {
            DWORD available = 0;
            if (!::PeekNamedPipe(client, nullptr, 0, nullptr, &available, nullptr))
                return {};
            // an idle pipe is served, because the host only answers on a pump (§10.3)
            if (available == 0) {
                host.pump();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            char buffer[4096];
            const DWORD want = available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
            DWORD got = 0;
            if (!::ReadFile(client, buffer, want, &got, nullptr) || got == 0)
                return {};
            for (DWORD index = 0; index < got; index++) {
                // a newline ends one reply, which is what the caller waits for (§10.3)
                if (buffer[index] == '\n') {
                    if (!out.empty() && out.back() == '\r')
                        out.pop_back();
                    return out;
                }
                out.push_back(buffer[index]);
            }
        }
        return {};
    }

    // read one buffered line without pumping, which lets a test observe whether a reply exists (§10.3)
    std::optional<std::string> try_read_line(HANDLE client, std::string& pending) {
        // a line already buffered is handed back first (§10.3)
        const std::size_t buffered = pending.find('\n');
        if (buffered != std::string::npos) {
            std::string line = pending.substr(0, buffered);
            pending.erase(0, buffered + 1);
            return line;
        }
        // the pipe is drained without waiting, because the caller measures the pump alone (§2.2)
        for (;;) {
            DWORD available = 0;
            if (!::PeekNamedPipe(client, nullptr, 0, nullptr, &available, nullptr))
                break;
            if (available == 0)
                break;
            char buffer[4096];
            const DWORD want = available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
            DWORD got = 0;
            if (!::ReadFile(client, buffer, want, &got, nullptr) || got == 0)
                break;
            pending.append(buffer, static_cast<std::size_t>(got));
            if (pending.find('\n') != std::string::npos)
                break;
        }
        // a line completed by the read is handed back (§10.3)
        const std::size_t newline = pending.find('\n');
        if (newline == std::string::npos)
            return std::nullopt;
        std::string line = pending.substr(0, newline);
        pending.erase(0, newline + 1);
        return line;
    }
} // namespace

TEST(AutomationHostWindows, AHostServesMcpOverANamedPipe) {
    // arrange a root the host observes, which is enough to start the endpoint (§10.3)
    int root = 0;
    automation::AutomationHost& host = automation::AutomationHost::instance();
    host.bind(dev::WindowBinding{.root = &root});
    ASSERT_TRUE(host.running());
    // assert the published endpoint is a named pipe rather than a filesystem socket (§10.3, AD-10)
    EXPECT_EQ(host.paths().socket.string().rfind("\\\\.\\pipe\\", 0), 0);
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    const HANDLE client = connect_to(host.paths().socket);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // act the client initializes MCP, which is the only protocol the transparent host speaks (§10.3, AD-20)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + core::Json(token).to_string() + "}}}";
    write_line(client, handshake);
    const std::string initialized = read_line(host, client);
    // assert the handshake was accepted, because a refused one explains every later failure (§10.3, AD-10)
    const std::optional<core::Json> init_reply = core::Json::parse(initialized);
    ASSERT_TRUE(init_reply.has_value());
    EXPECT_EQ(init_reply->member("error"), nullptr);
    // act the client lists the tools, which is the first request after a successful handshake (§10.3)
    write_line(client, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
    const std::string listing = read_line(host, client);
    const std::optional<core::Json> list_reply = core::Json::parse(listing);
    // assert the listed result exists, which proves the pipe carried a second request on the same conversation (§10.3)
    ASSERT_TRUE(list_reply.has_value());
    EXPECT_NE(list_reply->member("result"), nullptr);
    // exit the client and endpoint are released, which leaves the next test a clean host (§10.3)
    ::CloseHandle(client);
    host.unbind(&root);
    EXPECT_FALSE(host.running());
}

TEST(AutomationHostWindows, AQueuedReplySurvivesTheStopOfTheLastWindow) {
    // arrange a root the host observes, which is the window a close ends (§10.3)
    int root = 0;
    automation::AutomationHost& host = automation::AutomationHost::instance();
    host.bind(dev::WindowBinding{.root = &root});
    ASSERT_TRUE(host.running());
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    const HANDLE client = connect_to(host.paths().socket);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // the handshake is answered before the window closes, so the conversation is live (§10.3, AD-20)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + core::Json(token).to_string() + "}}}";
    write_line(client, handshake);
    (void)read_line(host, client);
    // act the last request is served, and the last window closes before the client reads the reply (§10.3)
    write_line(client, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
    host.pump();
    host.unbind(&root);
    // assert the reply outlived the stop, because a disconnect would have discarded it (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(read_line(host, client));
    ASSERT_TRUE(reply.has_value());
    const core::Json* result = reply->member("result");
    ASSERT_NE(result, nullptr);
    EXPECT_NE(result->member("tools"), nullptr);
    ::CloseHandle(client);
}

TEST(AutomationHostWindows, AScreenshotCrossesThePipeAsAnImage) {
    // arrange a real surface holding one presented frame, which is what a capture reads (§6.3)
    software::SoftwareRendererBackend backend;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{8.0f, 8.0f}, 1.0f);
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(NativeWindowHandle{}, metrics);
    ASSERT_NE(surface, nullptr);
    RenderContext& frame = surface->begin_frame();
    frame.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{8.0f, 8.0f}), Paint{.fill = Color::rgb(0.1f, 0.2f, 0.8f)});
    surface->end_frame();
    RenderExecutor executor(&backend);
    // act the host observes the surface, which starts the endpoint and permits the capture (§10.3)
    int root = 0;
    automation::AutomationHost& host = automation::AutomationHost::instance();
    host.bind(dev::WindowBinding{.root = &root, .surface = surface.get(), .executor = &executor, .has_tree = false});
    ASSERT_TRUE(host.running());
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    const HANDLE client = connect_to(host.paths().socket);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // the handshake is answered before the capture, because every request needs it (§10.3, AD-10)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + core::Json(token).to_string() + "}}}";
    write_line(client, handshake);
    (void)read_line(host, client);
    // act the client asks for the default png, which the worker encodes off the ui thread (§6.1, §10.3)
    write_line(client, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"capture.screenshot\",\"arguments\":{}}}");
    const std::string answered = read_line(host, client);
    // assert the reply is an image block, which is what a png is on this protocol (§10.3)
    const std::optional<core::Json> reply = core::Json::parse(answered);
    ASSERT_TRUE(reply.has_value());
    const core::Json* content = reply->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    const core::Json& block = content->as_array().at(0);
    EXPECT_EQ(block.member("type")->as_string(), "image");
    EXPECT_EQ(block.member("mimeType")->as_string(), "image/png");
    // act the first two base64 groups are decoded, which carry the signature's opening bytes (§10.3)
    const std::string encoded = block.member("data")->as_string();
    ASSERT_GE(encoded.size(), 8U);
    std::string png;
    for (std::size_t at = 0; at < 8; at += 4) {
        // every four characters carry three bytes, which the alphabet fixes (§10.3)
        std::uint32_t group = 0;
        for (std::size_t index = 0; index < 4; index++) {
            // the symbol is mapped to its six bit value, which is the base64 alphabet (§10.3)
            const char symbol = encoded[at + index];
            const std::uint32_t value = symbol >= 'A' && symbol <= 'Z' ? static_cast<std::uint32_t>(symbol - 'A') : symbol >= 'a' && symbol <= 'z' ? static_cast<std::uint32_t>(symbol - 'a' + 26) : symbol >= '0' && symbol <= '9' ? static_cast<std::uint32_t>(symbol - '0' + 52) : symbol == '+' ? 62U : 63U;
            // the six bits join the group, which is the inverse of the encoder (§10.3)
            group = (group << 6) | value;
        }
        // the group's three bytes are what the png signature opens with (§10.3)
        png.push_back(static_cast<char>((group >> 16) & 0xFFU));
        png.push_back(static_cast<char>((group >> 8) & 0xFFU));
        png.push_back(static_cast<char>(group & 0xFFU));
    }
    // assert the decoded bytes open with the png signature, which no other answer would carry (ISO 15948)
    ASSERT_GE(png.size(), 4U);
    EXPECT_EQ(static_cast<std::uint8_t>(png[0]), 0x89U);
    EXPECT_EQ(png.substr(1, 3), "PNG");
    // exit the client and endpoint are released, which leaves the next test a clean host (§10.3)
    ::CloseHandle(client);
    host.unbind(&root);
    EXPECT_FALSE(host.running());
}

TEST(AutomationHostWindows, ACaptureAnswersOnALaterPump) {
    // arrange a real surface holding one presented frame, which is what a capture reads (§6.3)
    software::SoftwareRendererBackend backend;
    const WindowMetrics metrics = WindowMetrics::from_logical(Size{64.0f, 64.0f}, 1.0f);
    const std::unique_ptr<RenderSurface> surface = backend.create_surface(NativeWindowHandle{}, metrics);
    ASSERT_NE(surface, nullptr);
    RenderContext& frame = surface->begin_frame();
    frame.draw_rect(Rect::from_origin_size(Point{0.0f, 0.0f}, Size{64.0f, 64.0f}), Paint{.fill = Color::rgb(0.1f, 0.2f, 0.8f)});
    surface->end_frame();
    RenderExecutor executor(&backend);
    // act the host observes the surface, which starts the endpoint and permits the capture (§10.3)
    int root = 0;
    automation::AutomationHost& host = automation::AutomationHost::instance();
    host.bind(dev::WindowBinding{.root = &root, .surface = surface.get(), .executor = &executor, .has_tree = false});
    ASSERT_TRUE(host.running());
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    const HANDLE client = connect_to(host.paths().socket);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // the handshake is answered before the capture, because every request needs it (§10.3, AD-10)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + core::Json(token).to_string() + "}}}";
    write_line(client, handshake);
    (void)read_line(host, client);
    // act the client asks for the default png, which the worker must encode off the ui thread (§6.1)
    write_line(client, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"capture.screenshot\",\"arguments\":{}}}");
    std::string pending;
    host.pump();
    // assert the first pump dispatched the capture without encoding it, because a synchronous encoder answers now (§6.1)
    EXPECT_FALSE(try_read_line(client, pending).has_value());
    // the deadline keeps a worker that never finishes from hanging the suite (§2.2)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::optional<std::string> answered;
    while (!answered && std::chrono::steady_clock::now() < deadline) {
        // the next pass polls the worker, which is what lets the ui thread return without the encode (§6.1)
        host.pump();
        answered = try_read_line(client, pending);
    }
    // assert the deferred image reply arrives, which is the answer the client reads (§10.3)
    ASSERT_TRUE(answered.has_value());
    const std::optional<core::Json> reply = core::Json::parse(*answered);
    ASSERT_TRUE(reply.has_value());
    const core::Json* content = reply->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    EXPECT_EQ(content->as_array().at(0).member("type")->as_string(), "image");
    // exit the client and endpoint are released, which leaves the next test a clean host (§10.3)
    ::CloseHandle(client);
    host.unbind(&root);
    EXPECT_FALSE(host.running());
}
