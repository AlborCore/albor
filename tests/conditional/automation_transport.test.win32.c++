#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include <gtest/gtest.h>

#include "albor/automation/automation_protocol.h"
#include "albor/automation/automation_transport.h"
#include "albor/automation/deferred_reply.h"

using namespace albor::automation;

namespace
{
    // the named pipe one test owns, which carries the process so parallel runs never share one (§10.3, AD-10)
    std::string pipe_name(const char* name) {
        // the process id and the test name make the pipe unique, because two hosts must never share an endpoint (§10.3)
        return "\\\\.\\pipe\\albor-auto-" + std::to_string(::GetCurrentProcessId()) + "-" + name;
    }

    // open the published pipe as a client would, which is what proves the server is reachable (§10.3)
    HANDLE connect_to(const std::string& name) {
        // the pipe name is ascii, so the wide form is a direct widening of the bytes (§10.3)
        const std::wstring wide(name.begin(), name.end());
        return ::CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    }

    // write one framed request, which is what a client sends (§10.3)
    void write_line(HANDLE client, std::string_view line) {
        // the newline is appended because the transport frames a request on it (§10.3)
        std::string bytes(line);
        bytes.push_back('\n');
        // the whole line is written once, because a local pipe accepts a small request whole (§10.3)
        DWORD written = 0;
        (void)::WriteFile(client, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    }

    // read one reply, retaining the bytes after its newline, which a pipelined client may have triggered (§10.3)
    std::string read_line(HANDLE client, std::string& pending) {
        // the deadline keeps a server that never answers from hanging the suite (§2.2)
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (std::chrono::steady_clock::now() < deadline) {
            // a buffered line is handed back before the pipe is read again (§10.3)
            const std::size_t newline = pending.find('\n');
            if (newline != std::string::npos) {
                std::string line = pending.substr(0, newline);
                pending.erase(0, newline + 1);
                // a carriage return is dropped, so a windows client still works (§10.3)
                if (!line.empty() && line.back() == '\r')
                    line.pop_back();
                return line;
            }
            // the available byte count is the nonblocking read, which avoids a blocking call on an idle pipe (§10.3)
            DWORD available = 0;
            if (!::PeekNamedPipe(client, nullptr, 0, nullptr, &available, nullptr)) {
                return {};
            }
            // an idle pipe yields to the server, which is where the reply is produced (§10.3)
            if (available == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            char buffer[4096];
            // the chunk is bounded by the available bytes and the local buffer, which keeps the read immediate (§10.3)
            const DWORD want = available < sizeof(buffer) ? available : static_cast<DWORD>(sizeof(buffer));
            DWORD got = 0;
            if (!::ReadFile(client, buffer, want, &got, nullptr) || got == 0) {
                return {};
            }
            // the bytes join the buffer, because one chunk may carry more than one reply (§10.3)
            pending.append(buffer, static_cast<std::size_t>(got));
        }
        return {};
    }

    // read one reply without retaining a tail, which a client that waits for each line does not need (§10.3)
    std::string read_line(HANDLE client) {
        std::string pending;
        return read_line(client, pending);
    }

    // pump the server until the caller is done, because one frame serves what arrived rather than a whole one (§10.3)
    void pump_until(std::atomic<bool>& done, AutomationTransport& transport) {
        // the loop runs while the caller has not finished, which is what an application frame loop does (§6.1, §10.3)
        while (!done.load()) {
            // one pass serves whatever arrived, and returns at once when nobody is waiting (§6.1, §10.3)
            (void)transport.serve_one();
            // the pass yields, because a tight loop would starve the client it is waiting for (§10.3)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    AutomationRegistry registry_with_probe(std::size_t* runs, bool permitted = true) {
        AutomationRegistry registry;
        registry.register_command("probe", [runs](const AutomationRequest&) {
            (*runs)++;
            return AutomationResult::answered("yes");
        });
        if (permitted)
            registry.allow("probe");
        return registry;
    }
} // namespace

TEST(AutomationTransport, ABuildWithATransportProvidesOne) {
    // arrange a registry with one command, which is all a transport needs to serve (§10.3)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    // act and assert the windows build now carries a local transport rather than the old refusal (§10.3, AD-10)
    ASSERT_NE(create_transport(registry), nullptr);
}

TEST(AutomationTransport, ListeningPublishesAUsableToken) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    // act the named pipe is bound, which is what makes the endpoint reachable (§10.3)
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe_name("token"), .token_path = {}}));
    // assert the session token is nonempty, because every client must present one (§10.3, AD-10)
    EXPECT_FALSE(transport->session_token().empty());
    transport->stop();
}

TEST(AutomationTransport, TheTokenFileIsPublished) {
    // arrange a token path under the temporary directory, which is where the host publishes it (§10.3, AD-10)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::filesystem::path token_path = std::filesystem::temp_directory_path() / ("albor-auto-" + std::to_string(::GetCurrentProcessId()) + "-token");
    // act
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe_name("file"), .token_path = token_path.string()}));
    // assert the file carries the session token, which is what a client reads before it connects (§10.3, AD-10)
    std::ifstream file(token_path);
    std::string written;
    std::getline(file, written);
    EXPECT_EQ(written, transport->session_token());
    transport->stop();
    // exit the token file is removed, because the test owns it rather than a host directory (§10.3)
    std::error_code ignored;
    std::filesystem::remove(token_path, ignored);
}

TEST(AutomationTransport, AClientAuthenticatesAndRunsAPermittedCommand) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("e2e");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    // the server runs on its own thread, because a named pipe server must serve while the client waits (§10.3)
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // act the client authenticates and runs a permitted command (§10.3, AD-10)
    write_line(client, encode_handshake(transport->session_token()));
    EXPECT_EQ(read_line(client), "!ok text ");
    write_line(client, "probe");
    EXPECT_EQ(read_line(client), "!ok text yes");
    ::CloseHandle(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 1U);
    transport->stop();
}

TEST(AutomationTransport, AClientWithTheWrongTokenIsRefused) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("wrong");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // act the client presents a token the session did not mint (§10.3, AD-10)
    write_line(client, encode_handshake("not-the-token"));
    EXPECT_EQ(read_line(client), "!refused authentication failed");
    ::CloseHandle(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 0U);
    transport->stop();
}

TEST(AutomationTransport, ACommandBeforeTheHandshakeIsRefusedOverTheWire) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("early");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // act a command arrives before any token was proved (§10.3, AD-10)
    write_line(client, "probe");
    EXPECT_EQ(read_line(client), "!refused authentication required");
    ::CloseHandle(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 0U);
    transport->stop();
}

TEST(AutomationTransport, AnUnpermittedCommandIsRefusedOverTheWire) {
    // arrange a command that is registered but never permitted (§10.3, AD-10)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs, false);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("blocked");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    write_line(client, encode_handshake(transport->session_token()));
    (void)read_line(client);
    // act
    write_line(client, "probe");
    // assert the allow list refused the command, because registration is not consent (§10.3, AD-10)
    EXPECT_EQ(read_line(client), "!refused command not allowed: probe");
    ::CloseHandle(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 0U);
    transport->stop();
}

TEST(AutomationTransport, ServingWithNobodyConnectedReturnsAtOnce) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("idle");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    // act the call is timed, because a blocking accept would stall the frame loop that calls it (§6.1, §10.3)
    const auto before = std::chrono::steady_clock::now();
    (void)transport->serve_one();
    const auto elapsed = std::chrono::steady_clock::now() - before;
    // assert it returned without waiting, because an application frame must never wait for a client (§6.1, §10.3)
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 250);
    transport->stop();
}

TEST(AutomationTransport, ALargeReplyArrivesWholeAndTheNextOneFollowsIt) {
    // arrange a reply far larger than the pipe buffer, which is what a frame becomes (§10.3)
    const std::string large(256u * 1024u, 'a');
    AutomationRegistry registry;
    registry.register_command("large", [large](const AutomationRequest&) { return AutomationResult::answered(large); });
    registry.allow("large");
    registry.register_command("probe", [](const AutomationRequest&) { return AutomationResult::answered("yes"); });
    registry.allow("probe");
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("large");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    write_line(client, encode_handshake(transport->session_token()));
    (void)read_line(client);
    // act the large reply is requested, then a small one behind it (§10.3)
    write_line(client, "large");
    const std::string received = read_line(client);
    write_line(client, "probe");
    const std::string next = read_line(client);
    ::CloseHandle(client);
    done.store(true);
    server.join();
    // assert the whole reply arrived and the stream stayed aligned, which a prefix left behind would break (§10.3)
    EXPECT_EQ(received, "!ok text " + large);
    EXPECT_EQ(next, "!ok text yes");
    transport->stop();
}

TEST(AutomationTransport, AReplyWrittenBeforeAStopIsStillReadable) {
    // arrange a registry whose command answers, which is the reply the stop must not discard (§10.3)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("closing");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // the handshake is answered on this thread, because the transport never needs a second one (§10.3)
    write_line(client, encode_handshake(transport->session_token()));
    (void)transport->serve_one();
    ASSERT_EQ(read_line(client), "!ok text ");
    // act the command runs, and its reply is buffered, which is the moment a closing window stops the host (§10.3)
    write_line(client, "probe");
    (void)transport->serve_one();
    transport->stop();
    // assert the reply outlived the stop, because only a disconnect would have discarded it (§10.3)
    EXPECT_EQ(read_line(client), "!ok text yes");
    EXPECT_EQ(runs, 1U);
    // assert the stopped conversation reads end of stream, because the reply was its last data (§10.3)
    char byte = 0;
    DWORD got = 0;
    const BOOL drained = ::ReadFile(client, &byte, 1, &got, nullptr);
    const DWORD error = ::GetLastError();
    EXPECT_FALSE(drained);
    EXPECT_EQ(got, 0U);
    EXPECT_EQ(error, ERROR_BROKEN_PIPE);
    ::CloseHandle(client);
}

TEST(AutomationTransport, AStopWithAConnectedClientLeavesTheEndpointUnavailable) {
    // arrange a served conversation, which is the state the deferred stop leaves behind (§10.3)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("closed");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    write_line(client, encode_handshake(transport->session_token()));
    (void)transport->serve_one();
    ASSERT_EQ(read_line(client), "!ok text ");
    // act the stop closes the listener while the client is still connected (§10.3)
    transport->stop();
    // assert a client can no longer open the endpoint, because a stopped server owns no pipe (§10.3)
    const HANDLE second = connect_to(pipe);
    EXPECT_EQ(second, INVALID_HANDLE_VALUE);
    if (second != INVALID_HANDLE_VALUE)
        ::CloseHandle(second);
    ::CloseHandle(client);
}

TEST(AutomationTransport, AClientWithAnUnfinishedLineIsDropped) {
    // arrange a silent client whose line never ends, which must not grow the server's buffer without bound (§10.3, AD-10)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("flood");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    // act the client exceeds the pending budget without a newline (§10.3, AD-10)
    const std::string flood(1024U * 1024U + 64U, 'x');
    std::size_t sent = 0;
    while (sent < flood.size()) {
        DWORD written = 0;
        if (!::WriteFile(client, flood.data() + sent, static_cast<DWORD>(flood.size() - sent), &written, nullptr) || written == 0)
            break;
        sent += static_cast<std::size_t>(written);
    }
    // assert the server closed the conversation, which is how an unfinished line ends (§10.3, AD-10)
    bool closed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        DWORD available = 0;
        if (!::PeekNamedPipe(client, nullptr, 0, nullptr, &available, nullptr)) {
            closed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(closed);
    EXPECT_EQ(runs, 0U);
    ::CloseHandle(client);
    done.store(true);
    server.join();
    transport->stop();
}

TEST(AutomationTransport, StoppingMakesTheEndpointUnavailable) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("cleanup");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    // act
    transport->stop();
    // assert a client can no longer open the endpoint, because a stopped server owns no pipe (§10.3)
    const HANDLE client = connect_to(pipe);
    EXPECT_EQ(client, INVALID_HANDLE_VALUE);
    if (client != INVALID_HANDLE_VALUE)
        ::CloseHandle(client);
}

TEST(AutomationTransport, ADeferredReplyArrivesOnALaterPump) {
    // arrange a command that completes on its own thread, which is what a capture worker does (§6.1, §10.3)
    AutomationRegistry registry;
    std::size_t runs = 0;
    registry.register_command("deferred", [&runs](const AutomationRequest&) {
        // the run is counted, because the transport must not run the request twice (§10.3)
        runs++;
        // the reply is completed after the request returns, which is the deferred path (§10.3)
        const std::shared_ptr<DeferredReply> reply = std::make_shared<DeferredReply>();
        std::thread([reply] {
            // the delay keeps the reply pending for at least one transport pass (§6.1)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            reply->complete(AutomationResult::answered("late"));
        }).detach();
        return AutomationResult::deferred(reply);
    });
    registry.register_command("probe", [&runs](const AutomationRequest&) {
        // the second run is counted, because it must wait for the deferred reply (§10.3)
        runs++;
        return AutomationResult::answered("yes");
    });
    registry.allow("deferred");
    registry.allow("probe");
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("deferred");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    const std::string token = transport->session_token();
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    std::string pending;
    write_line(client, encode_handshake(token));
    EXPECT_EQ(read_line(client, pending), "!ok text ");
    // act two requests are pipelined, where the first one has not finished yet (§10.3)
    write_line(client, "deferred");
    write_line(client, "probe");
    // assert the deferred reply lands first, because the transport holds the later request (§6.1, §10.3)
    EXPECT_EQ(read_line(client, pending), "!ok text late");
    EXPECT_EQ(read_line(client, pending), "!ok text yes");
    ::CloseHandle(client);
    done.store(true);
    server.join();
    transport->stop();
    // assert both commands ran, because the held request was served after the reply (§10.3)
    EXPECT_EQ(runs, 2U);
}

TEST(AutomationTransport, AClientThatLeavesWhileAReplyIsPendingIsReplaced) {
    // arrange a command whose reply lands after the client is gone, which the worker must survive (§6.1, §10.3)
    AutomationRegistry registry;
    std::size_t runs = 0;
    std::size_t slow_runs = 0;
    registry.register_command("slow", [&slow_runs](const AutomationRequest&) {
        // the deferred request is counted, because the test must prove it reached the worker (§10.3)
        slow_runs++;
        // the reply is completed on a detached thread, which outlives the closed pipe (§10.3)
        const std::shared_ptr<DeferredReply> reply = std::make_shared<DeferredReply>();
        std::thread([reply] {
            // the delay leaves the client time to close before the reply lands (§6.1)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            reply->complete(AutomationResult::answered("late"));
        }).detach();
        return AutomationResult::deferred(reply);
    });
    registry.register_command("probe", [&runs](const AutomationRequest&) {
        // the probe proves the transport accepted a new conversation after the first one ended (§10.3)
        runs++;
        return AutomationResult::answered("yes");
    });
    registry.allow("slow");
    registry.allow("probe");
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    ASSERT_NE(transport, nullptr);
    const std::string pipe = pipe_name("disconnect");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = pipe, .token_path = {}}));
    const std::string token = transport->session_token();
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const HANDLE client = connect_to(pipe);
    ASSERT_NE(client, INVALID_HANDLE_VALUE);
    write_line(client, encode_handshake(token));
    EXPECT_EQ(read_line(client), "!ok text ");
    // act the client asks for the deferred reply and leaves before it lands (§10.3)
    write_line(client, "slow");
    ::CloseHandle(client);
    // the deadline keeps a server that wedges on the closed peer from hanging the suite (§2.2)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    HANDLE second = INVALID_HANDLE_VALUE;
    while (second == INVALID_HANDLE_VALUE && std::chrono::steady_clock::now() < deadline) {
        // a busy pipe is retried, because the server reconnects its one instance after the close (§10.3)
        second = connect_to(pipe);
        if (second == INVALID_HANDLE_VALUE)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_NE(second, INVALID_HANDLE_VALUE);
    write_line(second, encode_handshake(token));
    EXPECT_EQ(read_line(second), "!ok text ");
    // assert the replacement conversation runs a command, because the closed reply never reached it (§10.3)
    write_line(second, "probe");
    EXPECT_EQ(read_line(second), "!ok text yes");
    ::CloseHandle(second);
    done.store(true);
    server.join();
    transport->stop();
    // assert the deferred request ran before the client left, because the test is about its pending reply (§10.3)
    EXPECT_EQ(slow_runs, 1U);
    EXPECT_EQ(runs, 1U);
}
