#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/ucred.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstring>
#include <optional>
#include <string>
#include <utility>

#include "albor/automation/automation_platform.h"
#include "albor/automation/automation_session.h"
#include "albor/automation/automation_session_connection.h"

namespace albor::automation::platform
{
    namespace
    {
        // the longest request a silent client may accumulate, which bounds the memory one connection holds (§10.3, AD-10)
        constexpr std::size_t MAX_PENDING_LINE = 1024U * 1024U;

        // the local transport, which is a unix domain socket and never a network one (§10.3, AD-10)
        class UnixSocketTransport final : public AutomationTransport
        {
        public:
            // the registry is taken at construction, because a transport that could dispatch nothing is useless (§10.3)
            explicit UnixSocketTransport(AutomationRegistry& registry) :
                m_factory(default_factory()), m_registry(registry), m_token(AutomationSession(registry).token()) {}

            ~UnixSocketTransport() override { stop(); }

            [[nodiscard]] bool listen(const AutomationEndpoint& endpoint) override {
                // a second bind on the same object is refused, because one server owns one endpoint (§10.3)
                if (m_fd >= 0)
                    return fail("already listening");
                // the address is cleared, because the kernel fills it and a short path must not read as garbage (§10.3)
                sockaddr_un address{};
                // the path is copied, because the endpoint outlives this call but the kernel needs its own bytes (§10.3)
                if (endpoint.socket_path.size() >= sizeof(address.sun_path))
                    return fail("the socket path is too long for a unix domain address");
                // the family names the address kind, which is what makes this a unix domain socket (§10.3, AD-10)
                address.sun_family = AF_UNIX;
                // the path is copied into the address, which is what the kernel binds (§10.3, AD-10)
                std::memcpy(address.sun_path, endpoint.socket_path.c_str(), endpoint.socket_path.size());
                // the listener is created, which is the only descriptor that can accept (§10.3)
                m_fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
                // a socket that failed to create has no listener, which the caller must know (§10.3)
                if (m_fd < 0)
                    return fail(std::string("socket: ") + std::strerror(errno));
                // a stale socket file is removed, because a crashed server leaves one behind (§10.3)
                ::unlink(endpoint.socket_path.c_str());
                // the address is bound, which is what makes the endpoint local and filesystem addressed (§10.3, AD-10)
                if (::bind(m_fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0) {
                    // the descriptor is released, because a failed bind owns nothing (§10.3)
                    close_listener();
                    return fail(std::string("bind: ") + std::strerror(errno));
                }
                // the path is remembered before any later step can fail, because every failure must unlink it (§10.3)
                m_socket_path = endpoint.socket_path;
                // the socket is restricted to its owner, because a world readable endpoint is not local (§10.3, AD-10)
                ::chmod(endpoint.socket_path.c_str(), S_IRUSR | S_IWUSR);
                // the listener is non blocking, because a blocking accept would stall the ui thread (§6.1, §10.3)
                const int flags = ::fcntl(m_fd, F_GETFL, 0);
                // the descriptor flags are set, which is what makes accept return rather than wait (§10.3)
                if (flags < 0 || ::fcntl(m_fd, F_SETFL, flags | O_NONBLOCK) < 0) {
                    // the descriptor is released, because a listener that could block owns nothing (§10.3)
                    close_listener();
                    // the failure is reported, because a blocking listener is not acceptable (§10.3)
                    return fail(std::string("non blocking listener: ") + std::strerror(errno));
                }
                // the listener starts accepting, which is the last step before a client may connect (§10.3)
                if (::listen(m_fd, 8) < 0) {
                    // the descriptor is released, because a failed listen owns nothing (§10.3)
                    close_listener();
                    return fail(std::string("listen: ") + std::strerror(errno));
                }
                // the token is published, because a client cannot authenticate what it cannot read (§10.3, AD-10)
                if (!publish_token(endpoint.token_path)) {
                    // the endpoint is removed, because a listener without its token cannot authenticate anyone (§10.3)
                    close_listener();
                    return false;
                }
                // the endpoint is ready, which is what the host reports to a client (§10.3)
                return true;
            }

            [[nodiscard]] bool serve_one() override {
                // a listener that was never bound cannot serve, which is a host error rather than a client refusal (§10.3)
                if (m_fd < 0)
                    return fail("not listening");
                // a client already connected is served first, because one conversation spans many frames (§10.3)
                if (m_client >= 0) {
                    // a reply that could not be written last frame is retried before anything is read (§10.3)
                    (void)flush_output();
                    // a client that could not take its reply is gone, so this frame has nothing left to serve (§10.3)
                    if (m_client < 0)
                        return true;
                    // a reply a worker finished since the last pass is delivered before more input is read (§6.1, §10.3)
                    if (deliver_pending())
                        return true;
                    // whatever it has sent is answered, and a frame never waits for more (§6.1, §10.3)
                    converse(m_client);
                    // the frame is done, because the next line arrives on a later frame (§10.3)
                    return true;
                }
                // the client is accepted, which is the first moment its identity can be checked (§10.3, AD-10)
                const int client = ::accept(m_fd, nullptr, nullptr);
                // a listener with nobody waiting is the normal case, and a frame must not wait for one (§6.1, §10.3)
                if (client < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                    return true;
                // any other failure leaves the listener intact, so the caller may serve again (§10.3)
                if (client < 0)
                    return fail(std::string("accept: ") + std::strerror(errno));
                // the accepted descriptor stays non blocking, because the frame may not wait on it (§6.1, §10.3)
                const int flags = ::fcntl(client, F_GETFL, 0);
                // the non blocking form is set explicitly, because a client must never stall the ui thread (§10.3)
                if (flags >= 0)
                    (void)::fcntl(client, F_SETFL, flags | O_NONBLOCK);
                // a disconnected peer must not raise a signal, because that would terminate the application (§10.3)
                const int one = 1;
                // the option is set on the accepted socket, which is where the kernel raises the signal (§10.3)
                (void)::setsockopt(client, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
                // the conversation is refused before any byte is read, when the peer is not this user (§10.3, AD-10)
                if (!same_user(client)) {
                    // the client is closed unread, so a refused peer sends nothing into the server (§10.3, AD-10)
                    ::close(client);
                    return true;
                }
                // the client is remembered, because a conversation spans frames (§10.3)
                m_client = client;
                // protocol per client, host can choose MCP (§10.3, AD-20)
                m_connection = m_factory(m_token);
                // empty factory, drop client (§10.3)
                if (!m_connection) {
                    // the client is closed, because no protocol can answer it (§10.3)
                    drop_client();
                    // the refusal is recorded, which is what the host logs (§10.3)
                    return fail("the connection factory built no connection");
                }
                // the pending line starts empty, because a conversation begins with no partial request (§10.3)
                m_pending.clear();
                // the output starts empty, because a new client has not been sent a reply yet (§10.3)
                m_output.clear();
                m_output_offset = 0;
                // the client is answered this frame, because its first line is usually already waiting (§10.3)
                converse(client);
                return true;
            }

            void set_connection_factory(ConnectionFactory factory) override {
                // an empty factory restores the raw protocol, which is what a manual host expects from the default (§10.3)
                m_factory = factory ? std::move(factory) : default_factory();
            }

            void stop() override {
                // the client is released first, because its connection may still refer to the registry (§10.3, AD-20)
                drop_client();
                // the listener is closed, which is what makes serve_one return thereafter (§4.1, §10.3)
                close_listener();
            }

            [[nodiscard]] const std::string& session_token() const override { return m_token; }

            [[nodiscard]] const std::string& last_error() const override { return m_error; }

        private:
            // build the raw connection the manual host protocol has always used (§10.3)
            [[nodiscard]] ConnectionFactory default_factory() {
                // the registry is borrowed, because the transport outlives every connection it builds (§10.3)
                return [this](std::string_view token) { return std::make_unique<SessionConnection>(m_registry, std::string(token)); };
            }

            // close the listener and remove its socket file, which a stop and a destruction both need (§10.3)
            void close_listener() {
                // a descriptor that was never opened is not closed twice (§10.3)
                if (m_fd >= 0) {
                    // the descriptor goes first, because a live socket file would refuse the next bind (§10.3)
                    ::close(m_fd);
                    // the handle is cleared, so nothing closes it a second time (§10.3)
                    m_fd = -1;
                }
                // the socket file is removed, because a stale one would refuse the next bind (§10.3)
                if (!m_socket_path.empty()) {
                    // the path is unlinked, which releases the endpoint for whoever binds next (§10.3)
                    ::unlink(m_socket_path.c_str());
                    // the path is cleared, so a second unlink does not remove someone else's socket (§10.3)
                    m_socket_path.clear();
                }
            }

            // release the connected client and everything the conversation buffered (§10.3)
            void drop_client() {
                // a client that was never accepted owns no descriptor (§10.3)
                if (m_client >= 0) {
                    // the descriptor is closed, which is what tells the peer the conversation ended (§10.3)
                    ::close(m_client);
                    // the handle is cleared, so nothing closes it twice (§10.3)
                    m_client = -1;
                }
                // destroy connection before borrowed registry (§10.3, AD-20)
                m_connection.reset();
                // a partial request belongs to a client that is gone (§10.3)
                m_pending.clear();
                // a partial reply belongs to a client that is gone (§10.3)
                m_output.clear();
                m_output_offset = 0;
            }

            // record a refusal and report it, so a host can log why a client was turned away (§10.3, AD-10)
            [[nodiscard]] bool fail(std::string error) {
                // the reason is kept, which is what the host reads (§10.3)
                m_error = std::move(error);
                return false;
            }

            // report whether the peer is the user that bound the socket (§10.3, AD-10)
            [[nodiscard]] bool same_user(int client) const {
                // the credentials are asked for, which is the only local way to learn the peer (§10.3, AD-10)
                xucred peer{};
                // the length is set first, because the kernel writes the structure it was given (§10.3, AD-10)
                socklen_t length = sizeof(peer);
                // the call returns the peer credentials, which is the whole of the local identity check (§10.3, AD-10)
                if (::getsockopt(client, SOL_LOCAL, LOCAL_PEERCRED, &peer, &length) < 0)
                    return false;
                // the peer must be this user, because a different user has no business driving this process (§10.3, AD-10)
                return peer.cr_uid == ::getuid();
            }

            // write the session token to the endpoint file, so a client can read what it must present (§10.3, AD-10)
            [[nodiscard]] bool publish_token(const std::string& path) {
                // an endpoint with no token file still listens, because a host may hand the token over another way (§10.3)
                if (path.empty())
                    return true;
                // the file is created readable only by its owner, because a shared token is no token at all (§10.3, AD-10)
                const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, S_IRUSR | S_IWUSR);
                // a token file that could not be written leaves the endpoint unauthenticated (§10.3, AD-10)
                if (file < 0)
                    return fail(std::string("token file: ") + std::strerror(errno));
                // the token written is this run's, which is what every connection authenticates against (§10.3)
                const std::string& token = m_token;
                // the token is written whole, because a truncated token would never authenticate (§10.3, AD-10)
                const ssize_t written = ::write(file, token.data(), token.size());
                // the descriptor is closed, which publishes the file to whoever reads it (§10.3, AD-10)
                ::close(file);
                // a token that did not fit is refused, because a partial token is a token nobody can use (§10.3, AD-10)
                if (written != static_cast<ssize_t>(token.size()))
                    return fail("the token did not fit the endpoint file");
                // the publication succeeded, so the endpoint is ready for a client (§10.3)
                return true;
            }

            // serve whatever one client has already sent, without waiting, because a frame may not block (§6.1, §10.3)
            void converse(int client) {
                // the loop drains the socket, because one non blocking read may leave a line for the next frame (§10.3)
                for (;;) {
                    // a request an earlier read already buffered is served before more bytes are read (§10.3)
                    const std::size_t newline = m_pending.find('\n');
                    // a buffered line is handled first, because a pending reply must not lose it (§6.1, §10.3)
                    if (newline != std::string::npos) {
                        // the line is copied before it is erased, because the handler may not see the next request (§10.3)
                        std::string line = m_pending.substr(0, newline);
                        // a carriage return is dropped, so a windows client still works (§10.3)
                        std::erase(line, '\r');
                        // the consumed line leaves the buffer, which keeps the next request readable (§10.3)
                        m_pending.erase(0, newline + 1);
                        // the line is handled by the connection, which is the only protocol seam (§10.3, AD-20)
                        const std::optional<std::string> reply = m_connection->handle(line);
                        // a notification takes no reply, so nothing joins the output (§10.3, §12.2)
                        if (reply) {
                            // the reply joins the output, which is flushed before more input is read (§10.3)
                            m_output += *reply;
                            // the newline frames the reply for the next read on the client side (§10.3)
                            m_output.push_back('\n');
                        }
                        // a reply that cannot be written ends the conversation (§10.3)
                        if (!flush_output())
                            return;
                        // a reply a worker still owns holds every later line until it lands (§6.1, §10.3)
                        if (m_connection->waiting())
                            return;
                        // the loop continues, because one read may carry several lines (§10.3)
                        continue;
                    }
                    // whatever has arrived is read, and a client that has sent nothing costs one read (§10.3)
                    char buffer[4096];
                    // the read is attempted, because the descriptor is non blocking and a wait would stall the ui (§10.3)
                    const ssize_t got = ::read(client, buffer, sizeof(buffer));
                    // a closed peer ends the conversation, which is the only way this read reports it (§10.3)
                    if (got == 0) {
                        // the descriptor is dropped, because the peer is gone (§10.3)
                        drop_client();
                        // nothing can be answered on a closed socket (§10.3)
                        return;
                    }
                    // a read error other than an empty buffer ends the conversation (§10.3)
                    if (got < 0) {
                        // the empty buffer is the normal case between two client messages (§10.3)
                        if (errno == EAGAIN || errno == EWOULDBLOCK)
                            return;
                        // other errors mean peer went away (§10.3)
                        drop_client();
                        return;
                    }
                    // the bytes join the pending buffer, which is what the next loop frames on (§10.3)
                    m_pending.append(buffer, static_cast<std::size_t>(got));
                    // the partial tail after the last newline is what the budget bounds (§10.3, AD-10)
                    const std::size_t last = m_pending.find_last_of('\n');
                    const std::size_t partial = last == std::string::npos ? m_pending.size() : m_pending.size() - last - 1;
                    // a full budget drops the client, because an unfinished line must not grow forever (§10.3, AD-10)
                    if (partial >= MAX_PENDING_LINE) {
                        // the client is dropped, which releases its descriptor and its partial line (§10.3)
                        drop_client();
                        // no answer goes to a client that exceeded the budget (§10.3)
                        return;
                    }
                }
            }

            // take a reply a worker finished, which reports whether the pass must stop for it (§6.1, §10.3)
            [[nodiscard]] bool deliver_pending() {
                // a connection with no pending request is answered by reading the client instead (§10.3)
                if (!m_connection || !m_connection->waiting())
                    return false;
                // the reply is taken when the worker has finished it, and nothing is written while it runs (§6.1)
                if (const std::optional<std::string> reply = m_connection->poll()) {
                    // the reply joins the output, which the same pass tries to deliver (§10.3)
                    m_output += *reply;
                    // the newline frames the reply for the next read on the client side (§10.3)
                    m_output.push_back('\n');
                }
                // the output is flushed before the pending state is read, because a failure drops the client (§10.3)
                if (!flush_output())
                    return true;
                // a reply that still waits on the worker holds the pass, because no later request may start (§6.1, §10.3)
                return m_connection && m_connection->waiting();
            }

            // write whatever the output buffer holds, retaining the remainder when the client cannot take it now (§10.3)
            [[nodiscard]] bool flush_output() {
                // a client that is gone owns no output, which a prior read already released (§10.3)
                if (m_client < 0)
                    return false;
                // the buffer is drained in order, because a reply is a sequence of bytes on the wire (§10.3)
                while (m_output_offset < m_output.size()) {
                    // the send starts at the first undelivered byte, which keeps a large reply linear (§10.3)
                    const ssize_t sent = ::send(m_client, m_output.data() + m_output_offset, m_output.size() - m_output_offset, 0);
                    // a full socket buffer keeps the remainder for the next frame rather than dropping it (§10.3)
                    if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
                        return true;
                    // a write error is the peer going away, which ends only this conversation (§10.3)
                    if (sent <= 0) {
                        // the descriptor and its buffers are released, because nothing can be delivered (§10.3)
                        drop_client();
                        // the caller stops serving this client (§10.3)
                        return false;
                    }
                    // the delivered bytes are counted, because erasing them would rewrite the tail on every send (§10.3)
                    m_output_offset += static_cast<std::size_t>(sent);
                }
                // the whole reply is delivered, so the buffer is released and the next reply starts fresh (§10.3)
                m_output.clear();
                m_output_offset = 0;
                return true;
            }

            // the listener descriptor, which is the only descriptor the server owns (§10.3)
            int m_fd = -1;

            // the socket path, which a stop must remove so the next bind can succeed (§10.3)
            std::string m_socket_path;

            // the last refusal, which the host logs (§10.3, AD-10)
            std::string m_error;

            // the client being served, or minus one when nobody is connected (§10.3)
            int m_client = -1;

            // the partial line the client is sending, because a request may straddle two frames (§10.3)
            std::string m_pending;

            // the reply the client has not taken yet, because a non blocking write may be partial (§10.3)
            std::string m_output;

            // the delivered prefix the next send skips: erasing it per send made a 44 MB frame take ten seconds (§10.3)
            std::size_t m_output_offset = 0;

            // protocol: raw default, MCP with host (§10.3, AD-20)
            std::unique_ptr<AutomationConnection> m_connection;

            // how a client connection is built, which is the seam the host uses to install MCP (§10.3, AD-20)
            ConnectionFactory m_factory;

            // the commands this server runs, which the allow list governs (§10.3, AD-10)
            AutomationRegistry& m_registry;

            // the token this run published, which every connection authenticates against (§10.3, AD-10)
            std::string m_token;
        };
    } // namespace

    bool available() {
        // a unix domain socket exists on every macos build this project supports (§10.3, AD-10)
        return true;
    }

    std::unique_ptr<AutomationTransport> build(AutomationRegistry& registry) {
        // the transport is handed back by value, which the host owns (§10.3)
        return std::make_unique<UnixSocketTransport>(registry);
    }
} // namespace albor::automation::platform
