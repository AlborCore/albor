#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#include "albor/automation/automation_transport.h"
#include "albor/automation/deferred_reply.h"

using namespace albor::automation;

namespace
{
    // a short path under the temporary directory, because the kernel caps a unix address length (§10.3, AD-10)
    std::string endpoint_path(const char* name) { return std::string("/tmp/albor-auto-") + std::to_string(::getpid()) + "-" + name; }

    // connect to the endpoint as a client would, which is what proves the server is reachable (§10.3)
    int connect_to(const std::string& path) {
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::memcpy(address.sun_path, path.c_str(), path.size());
        const int client = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (client < 0)
            return -1;
        if (::connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
            ::close(client);
            return -1;
        }
        return client;
    }

    void write_line(int client, const std::string& line) {
        const std::string framed = line + "\n";
        (void)::write(client, framed.data(), framed.size());
    }

    // a socket that refuses to block forever, because a hanging test hides the failure it is looking for (§2.2)
    void apply_timeout(int client) {
        // the timeout is set, so a server that never answers fails the read instead of hanging the suite (§2.2)
        timeval timeout{.tv_sec = 5, .tv_usec = 0};
        // the timeout alone bounds the read, because a non blocking descriptor would return empty at once (§2.2)
        ::setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    }

    std::string read_line(int client) {
        std::string out;
        char byte = 0;
        while (::read(client, &byte, 1) == 1 && byte != '\n')
            out.push_back(byte);
        return out;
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
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    ASSERT_NE(create_transport(registry), nullptr);
}

TEST(AutomationTransport, ListeningPublishesAUsableToken) {
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("token");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    EXPECT_FALSE(transport->session_token().empty());
    transport->stop();
}

TEST(AutomationTransport, AClientAuthenticatesAndRunsAPermittedCommand) {
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("e2e");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    const std::string token = transport->session_token();

    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, encode_handshake(token));
    EXPECT_EQ(read_line(client), "!ok text ");
    write_line(client, "probe");
    EXPECT_EQ(read_line(client), "!ok text yes");
    ::close(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 1U);
    transport->stop();
}

TEST(AutomationTransport, AClientWithTheWrongTokenIsRefused) {
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("wrong");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));

    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, encode_handshake("not-the-token"));
    EXPECT_EQ(read_line(client), "!refused authentication failed");
    ::close(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 0U);
    transport->stop();
}

TEST(AutomationTransport, ACommandBeforeTheHandshakeIsRefusedOverTheWire) {
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("early");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));

    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, "probe");
    EXPECT_EQ(read_line(client), "!refused authentication required");
    ::close(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 0U);
    transport->stop();
}

TEST(AutomationTransport, AnUnpermittedCommandIsRefusedOverTheWire) {
    std::size_t runs = 0;
    // the command is registered but never permitted, because registration is not consent (§10.3, AD-10)
    AutomationRegistry registry = registry_with_probe(&runs, false);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("blocked");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));

    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, encode_handshake(transport->session_token()));
    (void)read_line(client);
    write_line(client, "probe");
    EXPECT_EQ(read_line(client), "!refused command not allowed: probe");
    ::close(client);
    done.store(true);
    server.join();
    EXPECT_EQ(runs, 0U);
    transport->stop();
}

TEST(AutomationTransport, StoppingRemovesTheSocketFile) {
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("cleanup");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    ASSERT_NE(::access(socket.c_str(), F_OK), -1);
    transport->stop();
    EXPECT_EQ(::access(socket.c_str(), F_OK), -1);
}

TEST(AutomationTransport, ABoundSocketIsNotWorldReadable) {
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("perm");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    struct stat info{};
    ASSERT_EQ(::stat(socket.c_str(), &info), 0);
    EXPECT_EQ(info.st_mode & 077, 0);
    transport->stop();
}

TEST(AutomationTransport, ServingWithNobodyConnectedReturnsAtOnce) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("idle");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    // act the call is timed, because a blocking accept would stall the frame loop that calls it (§6.1, §10.3)
    const auto before = std::chrono::steady_clock::now();
    (void)transport->serve_one();
    const auto elapsed = std::chrono::steady_clock::now() - before;
    // assert it returned without waiting, because an application frame must never wait for a client (§6.1, §10.3)
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 250);
    transport->stop();
}

TEST(AutomationTransport, AConnectedClientDoesNotStallTheServer) {
    // arrange
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("spans");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    // act the client sends a handshake and then stays silent, which is what an idle tool looks like (§10.3)
    write_line(client, encode_handshake(transport->session_token()));
    (void)transport->serve_one();
    EXPECT_EQ(read_line(client), "!ok text ");
    // assert further passes keep returning while the client is quiet, because a frame loop calls this every frame (§6.1)
    for (int pass = 0; pass < 20; pass++) {
        const auto before = std::chrono::steady_clock::now();
        (void)transport->serve_one();
        EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - before).count(), 250);
    }
    // act the client speaks again, which is what proves the conversation survived the quiet (§10.3)
    write_line(client, "probe");
    (void)transport->serve_one();
    EXPECT_EQ(read_line(client), "!ok text yes");
    // exit
    ::close(client);
    EXPECT_EQ(runs, 1U);
    transport->stop();
}

TEST(AutomationTransport, ALargeReplyArrivesWholeAndTheNextOneFollowsIt) {
    // arrange a layer whose answer is far larger than one socket buffer, which is what a frame becomes (§10.3)
    const std::string large(256u * 1024u, 'a');
    AutomationRegistry registry;
    registry.register_command("large", [large](const AutomationRequest&) { return AutomationResult::answered(large); });
    registry.allow("large");
    registry.register_command("probe", [](const AutomationRequest&) { return AutomationResult::answered("yes"); });
    registry.allow("probe");
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("large");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    const std::string token = transport->session_token();
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, encode_handshake(token));
    // the handshake answer is small, which the test drains before the large one (§10.3)
    (void)read_line(client);
    // act the large reply is requested, then a small one behind it (§10.3)
    write_line(client, "large");
    std::string received;
    char chunk[65536];
    ssize_t got = 0;
    while ((got = ::read(client, chunk, sizeof(chunk))) > 0) {
        received.append(chunk, static_cast<std::size_t>(got));
        if (!received.empty() && received.back() == '\n')
            break;
    }
    write_line(client, "probe");
    const std::string next = read_line(client);
    ::close(client);
    done.store(true);
    server.join();
    // assert the whole reply arrived and the stream stayed aligned, which a prefix left behind would break (§10.3)
    EXPECT_EQ(received, "!ok text " + large + "\n");
    EXPECT_EQ(next, "!ok text yes");
    transport->stop();
}

TEST(AutomationTransport, AReplyWrittenBeforeAStopIsStillReadable) {
    // arrange a registry whose command answers, which is the reply the stop must not discard (§10.3)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("closing");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    // the handshake is answered on this thread, because the transport never needs a second one (§10.3)
    write_line(client, encode_handshake(transport->session_token()));
    (void)transport->serve_one();
    ASSERT_EQ(read_line(client), "!ok text ");
    // act the command runs, and its reply is buffered, which is the moment a closing window stops the host (§10.3)
    write_line(client, "probe");
    (void)transport->serve_one();
    transport->stop();
    // assert the reply outlived the stop, because the closed socket still delivers what it buffered (§10.3)
    EXPECT_EQ(read_line(client), "!ok text yes");
    EXPECT_EQ(runs, 1U);
    // assert the stopped conversation reads end of stream, because the reply was its last data (§10.3)
    char byte = 0;
    EXPECT_EQ(::read(client, &byte, 1), 0);
    ::close(client);
}

TEST(AutomationTransport, AStopWithAConnectedClientLeavesTheEndpointUnavailable) {
    // arrange a served conversation, which is the state the deferred stop leaves behind (§10.3)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("closed");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, encode_handshake(transport->session_token()));
    (void)transport->serve_one();
    ASSERT_EQ(read_line(client), "!ok text ");
    // act the stop closes the listener while the client is still connected (§10.3)
    transport->stop();
    // assert a client can no longer connect, because the socket file is gone with the listener (§10.3)
    EXPECT_EQ(connect_to(socket), -1);
    ::close(client);
}

TEST(AutomationTransport, AClientWithAnUnfinishedLineIsDropped) {
    // arrange a silent client whose line never ends, which must not grow the server's buffer without bound (§10.3, AD-10)
    std::size_t runs = 0;
    AutomationRegistry registry = registry_with_probe(&runs);
    const std::unique_ptr<AutomationTransport> transport = create_transport(registry);
    const std::string socket = endpoint_path("flood");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    // a dropped peer must not kill the test process with SIGPIPE (§10.3)
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int ignore = 1;
    (void)::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &ignore, sizeof(ignore));
    const int flags = 0;
#endif
    // act the client exceeds the pending budget without a newline (§10.3, AD-10)
    const std::string flood(1024U * 1024U + 64U, 'x');
    std::size_t sent = 0;
    while (sent < flood.size()) {
        const ssize_t wrote = ::send(client, flood.data() + sent, flood.size() - sent, flags);
        if (wrote <= 0)
            break;
        sent += static_cast<std::size_t>(wrote);
    }
    // assert the server closed the conversation, which is how an unfinished line ends (§10.3, AD-10)
    bool closed = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    char byte = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        if (::read(client, &byte, 1) == 0) {
            closed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_TRUE(closed);
    EXPECT_EQ(runs, 0U);
    ::close(client);
    done.store(true);
    server.join();
    transport->stop();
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
    const std::string socket = endpoint_path("deferred");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    const std::string token = transport->session_token();
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, encode_handshake(token));
    EXPECT_EQ(read_line(client), "!ok text ");
    // act two requests are pipelined, where the first one has not finished yet (§10.3)
    write_line(client, "deferred");
    write_line(client, "probe");
    // assert the deferred reply lands first, because the transport holds the later request (§6.1, §10.3)
    EXPECT_EQ(read_line(client), "!ok text late");
    EXPECT_EQ(read_line(client), "!ok text yes");
    ::close(client);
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
        // the reply is completed on a detached thread, which outlives the closed connection (§10.3)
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
    const std::string socket = endpoint_path("disconnect");
    ASSERT_TRUE(transport->listen(AutomationEndpoint{.socket_path = socket, .token_path = {}}));
    const std::string token = transport->session_token();
    std::atomic<bool> done{false};
    std::thread server([&] { pump_until(done, *transport); });
    const int client = connect_to(socket);
    ASSERT_NE(client, -1);
    apply_timeout(client);
    write_line(client, encode_handshake(token));
    EXPECT_EQ(read_line(client), "!ok text ");
    // act the client asks for the deferred reply and leaves before it lands (§10.3)
    write_line(client, "slow");
    ::close(client);
    // the deadline keeps a server that wedges on the closed peer from hanging the suite (§2.2)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    int second = -1;
    while (second < 0 && std::chrono::steady_clock::now() < deadline) {
        // the listener queues the new client while the old reply is still pending (§10.3)
        second = connect_to(socket);
        if (second < 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ASSERT_NE(second, -1);
    apply_timeout(second);
    write_line(second, encode_handshake(token));
    EXPECT_EQ(read_line(second), "!ok text ");
    // assert the replacement conversation runs a command, because the closed reply never reached it (§10.3)
    write_line(second, "probe");
    EXPECT_EQ(read_line(second), "!ok text yes");
    ::close(second);
    done.store(true);
    server.join();
    transport->stop();
    // assert the deferred request ran before the client left, because the test is about its pending reply (§10.3)
    EXPECT_EQ(slow_runs, 1U);
    EXPECT_EQ(runs, 1U);
}
