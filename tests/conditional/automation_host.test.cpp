#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "albor/automation/capture_commands.h"
#include "albor/automation/command_commands.h"
#include "albor/automation/host/automation_host.h"
#include "albor/automation/host/capture_target.h"
#include "albor/automation/host/host_state.h"
#include "albor/automation/host/input_commands.h"
#include "albor/automation/semantic_commands.h"
#include "albor/core/dev_hook.h"
#include "albor/core/json.h"
#include "albor/core/paint.h"
#include "albor/render/render-software/software_render_surface.h"
#include "albor/render/render-software/software_renderer_backend.h"
#include "albor/render/render_context.h"
#include "albor/render/render_executor.h"
#include "albor/window/window_metrics.h"

TEST(AutomationHost, AHostStartsWhenBound) {
    // arrange a dummy root, which the host only checks for null before it starts the server (§10.3)
    int dummy_root = 42;
    // act bind the dummy root to the host
    albor::automation::AutomationHost::instance().bind(albor::dev::WindowBinding{.root = &dummy_root});
    // assert the host reports running and published paths
    albor::automation::AutomationHost& host = albor::automation::AutomationHost::instance();
    EXPECT_TRUE(host.running());
    EXPECT_FALSE(host.paths().socket.empty());
    EXPECT_FALSE(host.paths().token.empty());
    // cleanup the binding, so the next test starts from an empty host regardless of stack reuse (§10.3)
    albor::automation::AutomationHost::instance().unbind(&dummy_root);
}

TEST(AutomationHost, AHostStopsWhenUnbound) {
    // arrange a dummy root, which is released in the same test that binds it (§10.3)
    int dummy_root = 99;
    // act bind then unbind the dummy root
    albor::automation::AutomationHost::instance().bind(albor::dev::WindowBinding{.root = &dummy_root});
    albor::automation::AutomationHost& host = albor::automation::AutomationHost::instance();
    EXPECT_TRUE(host.running());
    albor::automation::AutomationHost::instance().unbind(&dummy_root);
    // assert the last close stops the endpoint, because no tree is left to observe (§10.3)
    EXPECT_FALSE(host.running());
}

TEST(HostBindingsChecks, CarriesEveryHandleIntoTheActiveBinding) {
    // arrange one tree whose five handles are distinct addresses, which is what the seam hands over (§12.1)
    albor::automation::HostBindings bindings;
    int root = 1;
    int engine = 2;
    int text = 3;
    int surface = 4;
    int executor = 5;
    // act the tree is bound, which is the only entry point the host has (§10.3)
    bindings.bind(albor::dev::WindowBinding{.root = &root, .engine = &engine, .text = &text, .surface = &surface, .executor = &executor, .has_tree = true});
    // assert every handle arrived, because a capture needs the surface and the executor too (§6.3)
    const albor::automation::HostBinding* active = bindings.active();
    ASSERT_NE(active, nullptr);
    EXPECT_EQ(bindings.count(), 1U);
    EXPECT_EQ(active->root, &root);
    EXPECT_EQ(active->engine, &engine);
    EXPECT_EQ(active->text, &text);
    EXPECT_EQ(active->surface, &surface);
    EXPECT_EQ(active->executor, &executor);
    EXPECT_TRUE(active->has_tree);
}

TEST(HostBindingsChecks, RebindingTheSameRootReplacesEveryHandle) {
    // arrange one tree bound with a first surface, which a resize or a rewire would replace (§6.3)
    albor::automation::HostBindings bindings;
    int root = 1;
    int first_surface = 2;
    int second_surface = 3;
    bindings.bind(albor::dev::WindowBinding{.root = &root, .surface = &first_surface});
    // act the same root is bound again with a second surface (§10.3)
    bindings.bind(albor::dev::WindowBinding{.root = &root, .surface = &second_surface});
    // assert the tree appears once and the new handle wins, because a stale surface would capture the old layer (§6.3)
    ASSERT_NE(bindings.active(), nullptr);
    EXPECT_EQ(bindings.count(), 1U);
    EXPECT_EQ(bindings.active()->surface, &second_surface);
}

TEST(HostBindingsChecks, RebindingTheSameRootMovesItToTheFront) {
    // arrange two trees, where the second is the active one (§10.3)
    albor::automation::HostBindings bindings;
    int first_root = 1;
    int second_root = 2;
    int first_surface = 3;
    int rebound_surface = 4;
    bindings.bind(albor::dev::WindowBinding{.root = &first_root, .surface = &first_surface});
    bindings.bind(albor::dev::WindowBinding{.root = &second_root});
    // act the first tree is bound again, which makes it the window the user just focused (§10.3)
    bindings.bind(albor::dev::WindowBinding{.root = &first_root, .surface = &rebound_surface});
    // assert both trees survive and the rebound one is active with its new handle (§10.3)
    ASSERT_NE(bindings.active(), nullptr);
    EXPECT_EQ(bindings.count(), 2U);
    EXPECT_EQ(bindings.active()->root, &first_root);
    EXPECT_EQ(bindings.active()->surface, &rebound_surface);
}

TEST(HostBindingsChecks, UnbindingTheActiveWindowFallsBackWithItsOwnHandles) {
    // arrange two trees with distinct surfaces, where the second is active (§10.3)
    albor::automation::HostBindings bindings;
    int first_root = 1;
    int second_root = 2;
    int first_surface = 3;
    int second_surface = 4;
    bindings.bind(albor::dev::WindowBinding{.root = &first_root, .surface = &first_surface});
    bindings.bind(albor::dev::WindowBinding{.root = &second_root, .surface = &second_surface});
    // act the active window closes, which leaves the first one to answer (§10.3, §5.2)
    bindings.unbind(&second_root);
    // assert the fallback carries its own surface, because the closed window's layer is gone (§5.2, §6.3)
    ASSERT_NE(bindings.active(), nullptr);
    EXPECT_EQ(bindings.count(), 1U);
    EXPECT_EQ(bindings.active()->root, &first_root);
    EXPECT_EQ(bindings.active()->surface, &first_surface);
}

TEST(HostBindingsChecks, APopupIsCapturedSeparatelyFromTheMainWindow) {
    // arrange a main tree and a popup surface, which the stage binds as it opens the transient (§5.2, §10.3)
    albor::automation::HostBindings bindings;
    int main_root = 1;
    int main_surface = 2;
    int popup_root = 3;
    int popup_surface = 4;
    bindings.bind(albor::dev::WindowBinding{.root = &main_root, .surface = &main_surface, .has_tree = true, .semantic_tree = true, .visible = true});
    bindings.bind(albor::dev::WindowBinding{.root = &popup_root, .surface = &popup_surface, .popup = true});
    // act assert the main capture still reads the ordinary window, while the popup capture reads the transient (§10.3)
    ASSERT_NE(bindings.active_main(), nullptr);
    EXPECT_EQ(bindings.active_main()->root, &main_root);
    ASSERT_NE(bindings.newest_popup(), nullptr);
    EXPECT_EQ(bindings.newest_popup()->root, &popup_root);
    // assert the semantic tree stays on the main window, because a popup does not replace it (§10.3)
    ASSERT_NE(bindings.active_tree(), nullptr);
    EXPECT_EQ(bindings.active_tree()->root, &main_root);
    // act the popup closes, which leaves no popup capture behind (§5.2)
    bindings.unbind(&popup_root);
    EXPECT_EQ(bindings.newest_popup(), nullptr);
    ASSERT_NE(bindings.active_main(), nullptr);
    EXPECT_EQ(bindings.active_main()->root, &main_root);
}

TEST(HostBindingsChecks, AVisiblePopupBecomesTheActiveSemanticTree) {
    // arrange a main tree and a popup that carries its own semantic tree (§10.3)
    albor::automation::HostBindings bindings;
    int main_root = 1;
    int popup_root = 2;
    bindings.bind(albor::dev::WindowBinding{.root = &main_root, .semantic_tree = true, .visible = true});
    bindings.bind(albor::dev::WindowBinding{.root = &popup_root, .popup = true, .semantic_tree = true, .visible = true});
    // act assert the shown popup is the tree a client drives while the menu is open (§10.3)
    ASSERT_NE(bindings.active_tree(), nullptr);
    EXPECT_EQ(bindings.active_tree()->root, &popup_root);
    // act the popup hides, which the stage rebinds without destroying the retained tree (§5.1, §10.3)
    bindings.bind(albor::dev::WindowBinding{.root = &popup_root, .popup = true, .semantic_tree = true, .visible = false});
    // assert the main tree is active again, because a hidden popup is not on screen (§10.3)
    ASSERT_NE(bindings.active_tree(), nullptr);
    EXPECT_EQ(bindings.active_tree()->root, &main_root);
    // act a popup without a semantic tree is bound, which a hand drawn transient may be (§10.3)
    bindings.bind(albor::dev::WindowBinding{.root = &popup_root, .popup = true, .visible = true});
    // assert it never displaces the main semantic tree (§10.3)
    ASSERT_NE(bindings.active_tree(), nullptr);
    EXPECT_EQ(bindings.active_tree()->root, &main_root);
}

TEST(HostBindingsChecks, AHiddenMainWindowFallsBackToTheNewestVisibleTree) {
    // arrange two visible main trees, where the older one is the first bound (§10.3)
    albor::automation::HostBindings bindings;
    int first_root = 1;
    int second_root = 2;
    bindings.bind(albor::dev::WindowBinding{.root = &first_root, .semantic_tree = true, .visible = true});
    bindings.bind(albor::dev::WindowBinding{.root = &second_root, .semantic_tree = true, .visible = true});
    // act the older window hides, which the stage reports by rebinding it invisible (§5.1, §10.3)
    bindings.bind(albor::dev::WindowBinding{.root = &first_root, .semantic_tree = true, .visible = false});
    // assert the hidden window does not become active merely because it was rebound last (§10.3)
    ASSERT_NE(bindings.active_tree(), nullptr);
    EXPECT_EQ(bindings.active_tree()->root, &second_root);
    // act the remaining window hides too, which leaves no visible tree (§5.1)
    bindings.bind(albor::dev::WindowBinding{.root = &second_root, .semantic_tree = true, .visible = false});
    // assert no hidden tree answers a semantic command (§10.3)
    EXPECT_EQ(bindings.active_tree(), nullptr);
}

TEST(HostBindingsChecks, AHandDrawnBindingOffersNoCaptureHandles) {
    // arrange a tree offered without a surface, which is what a headless host hands over (§10.3)
    albor::automation::HostBindings bindings;
    int root = 1;
    // act the tree is bound with a root alone (§10.3)
    bindings.bind(albor::dev::WindowBinding{.root = &root});
    // assert neither capture handle arrived, which is the state a capture must refuse (§6.3)
    ASSERT_NE(bindings.active(), nullptr);
    EXPECT_EQ(bindings.active()->surface, nullptr);
    EXPECT_EQ(bindings.active()->executor, nullptr);
    EXPECT_FALSE(bindings.active()->has_tree);
}

TEST(HostBindingsChecks, NoBindingSurvivesTheLastUnbind) {
    // arrange an empty stack, which is the state before any window exists (§10.3)
    albor::automation::HostBindings bindings;
    int root = 1;
    int surface = 2;
    // act and assert nothing is active before the first bind, because a capture has nothing to read (§10.3)
    EXPECT_TRUE(bindings.empty());
    EXPECT_EQ(bindings.active(), nullptr);
    bindings.bind(albor::dev::WindowBinding{.root = &root, .surface = &surface});
    bindings.unbind(&root);
    // assert the last close leaves no handle behind, which is what stops a capture after teardown (§5.2)
    EXPECT_TRUE(bindings.empty());
    EXPECT_EQ(bindings.active(), nullptr);
}

TEST(HostBindingsChecks, AHandDrawnWindowDoesNotShadowTheTree) {
    // arrange a real window under a hand drawn one, which is the order hello-world leaves behind (§6.1)
    albor::automation::HostBindings bindings;
    int tree_root = 1;
    int hand_drawn_root = 2;
    int hand_drawn_surface = 3;
    bindings.bind(albor::dev::WindowBinding{.root = &tree_root, .has_tree = true, .semantic_tree = true, .visible = true});
    bindings.bind(albor::dev::WindowBinding{.root = &hand_drawn_root, .surface = &hand_drawn_surface});
    // act and assert the capture still reads the newest window, because it carries a surface (§6.3)
    ASSERT_NE(bindings.active(), nullptr);
    EXPECT_EQ(bindings.active()->root, &hand_drawn_root);
    // assert the semantic commands keep the tree, because a hand drawn window would answer an empty one (§10.3)
    ASSERT_NE(bindings.active_tree(), nullptr);
    EXPECT_EQ(bindings.active_tree()->root, &tree_root);
}

// the client end of one conversation, which is what an out of process tool holds (§10.3)
struct HostClient
{
    // the connected descriptor, which the destructor closes
    int fd = -1;

    // the bytes read but not yet consumed, which a line protocol keeps between reads
    std::string pending;

    // connect to the published socket, which is the only endpoint the host offers (§10.3)
    static HostClient connect_to(const std::filesystem::path& socket);

    // send one line, which the transport frames on the newline (§10.3)
    void send(std::string_view line);

    // read one reply, pumping the host while the transport has nothing to hand over (§10.3)
    std::string read_line(albor::automation::AutomationHost& host);

    // read one buffered line without pumping, which lets a test observe whether a reply exists (§10.3)
    std::optional<std::string> try_read_line();

    // close the descriptor, which ends only this conversation (§10.3)
    ~HostClient() {
        if (fd >= 0)
            ::close(fd);
    }
};

HostClient HostClient::connect_to(const std::filesystem::path& socket) {
    HostClient client;
    client.fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    // a descriptor the process cannot open leaves the test to assert on the failure (§10.3)
    if (client.fd < 0)
        return client;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket.string().c_str());
    // the connection is attempted once, because a host that is not listening has nothing to answer (§10.3)
    if (::connect(client.fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        ::close(client.fd);
        client.fd = -1;
        return client;
    }
    // a read timeout keeps the test from hanging when a reply never arrives (§10.3)
    timeval timeout{};
    timeout.tv_sec = 0;
    timeout.tv_usec = 20000;
    ::setsockopt(client.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    return client;
}

void HostClient::send(std::string_view line) {
    // the newline is what completes the request, so it is appended here (§10.3)
    std::string bytes(line);
    bytes.push_back('\n');
    // the whole line is written, which is what a client does regardless of chunking (§10.3)
    (void)::write(fd, bytes.data(), bytes.size());
}

std::string HostClient::read_line(albor::automation::AutomationHost& host) {
    // the deadline bounds the wait, because a transport that never answers must fail the test (§10.3)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
        // a buffered line is handed back before the transport is pumped again (§10.3)
        const std::size_t newline = pending.find('\n');
        if (newline != std::string::npos) {
            std::string line = pending.substr(0, newline);
            pending.erase(0, newline + 1);
            return line;
        }
        // the host serves one pass, which is what an application frame does (§6.1, §10.3)
        host.pump();
        char chunk[4096];
        const ssize_t got = ::read(fd, chunk, sizeof(chunk));
        if (got > 0)
            pending.append(chunk, static_cast<std::size_t>(got));
    }
    return {};
}

std::optional<std::string> HostClient::try_read_line() {
    // a buffered line is handed back before the socket is read again (§10.3)
    const std::size_t buffered = pending.find('\n');
    if (buffered != std::string::npos) {
        std::string line = pending.substr(0, buffered);
        pending.erase(0, buffered + 1);
        return line;
    }
    // the socket is drained without waiting, because the caller measures the pump alone (§2.2)
    char chunk[4096];
    for (;;) {
        const ssize_t got = ::recv(fd, chunk, sizeof(chunk), MSG_DONTWAIT);
        if (got <= 0)
            break;
        pending.append(chunk, static_cast<std::size_t>(got));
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

namespace
{
    // the backend that parks the render thread inside one frame, which is a drawable that never arrives (§6.1)
    class GatedRendererBackend final : public albor::RendererBackend
    {
    public:
        [[nodiscard]] bool ready() const override { return true; }

        [[nodiscard]] std::unique_ptr<albor::RenderSurface> create_surface(albor::NativeWindowHandle, const albor::WindowMetrics&) override { return nullptr; }

        void resize_surface(albor::RenderSurface&, const albor::WindowMetrics&) override {}

        albor::FrameOutcome execute_frame(albor::RenderSurface&, const albor::FrameScene&) override {
            // the lock is taken because the test waits on the parked frame (§6.1)
            std::unique_lock<std::mutex> lock(m_mutex);
            // the arrival is published, because the capture must start while the frame is in flight (§6.1)
            m_arrived = true;
            // the test is woken, which makes the capture start deterministic (§6.1)
            m_condition.notify_all();
            // the frame parks until the test releases it, which no drawable would otherwise end (§6.1)
            m_condition.wait(lock, [this] { return m_released; });
            return albor::FrameOutcome::Presented;
        }

        // wait until the render thread is parked inside one frame (§6.1)
        void wait_until_arrived() {
            // the lock is taken because the render thread raises the flag under it (§6.1)
            std::unique_lock<std::mutex> lock(m_mutex);
            // the wait ends when the frame arrived, which is the state the capture needs (§6.1)
            m_condition.wait(lock, [this] { return m_arrived; });
        }

        // let the parked frame finish, which releases the render thread (§6.1)
        void release() {
            {
                // the lock is taken because the render thread reads the flag under it (§6.1)
                const std::lock_guard<std::mutex> lock(m_mutex);
                // the flag ends the park, which lets the executor finish the frame (§6.1)
                m_released = true;
            }
            // the render thread is woken, because it waits for the release (§6.1)
            m_condition.notify_all();
        }

        ~GatedRendererBackend() override { release(); }

    private:
        // the lock the park and the arrival share (§6.1)
        std::mutex m_mutex;

        // the condition the test and the render thread wait on (§6.1)
        std::condition_variable m_condition;

        // whether the render thread reached the parked frame (§6.1)
        bool m_arrived = false;

        // whether the test released the parked frame (§6.1)
        bool m_released = false;
    };

    // the surface that reports a presented frame yet hands back no bytes, which a capture must refuse (§6.3)
    class EmptyReadSurface final : public albor::RenderSurface
    {
    public:
        explicit EmptyReadSurface(albor::WindowMetrics metrics, bool valid = true) :
            m_valid(valid), m_metrics(metrics), m_surface(albor::software::SoftwareRenderSurface::create(metrics)) {}

        [[nodiscard]] bool valid() const override { return m_valid; }

        [[nodiscard]] const albor::WindowMetrics& metrics() const override { return m_metrics; }

        void resize(const albor::WindowMetrics& metrics) override {
            // the delegate follows the extent, because the interface hands out its context (§6.2)
            m_metrics = metrics;
            m_surface->resize(metrics);
        }

        albor::RenderContext& begin_frame() override { return m_surface->begin_frame(); }

        void end_frame() override { m_surface->end_frame(); }

        [[nodiscard]] std::size_t presented_frames() const override { return 1; }

        [[nodiscard]] std::vector<std::uint8_t> read_pixels() const override { return {}; }

        [[nodiscard]] std::vector<std::uint8_t> read_pixels_for(std::chrono::milliseconds budget) const override {
            // a delay spends the capture budget, which is what an occluded device looks like (§6.3)
            if (read_delay > std::chrono::milliseconds::zero())
                std::this_thread::sleep_for(read_delay);
            (void)budget;
            return {};
        }

        // the delay a read spends before it reports nothing, which an expiry test sets (§6.3)
        std::chrono::milliseconds read_delay{0};

    private:
        // whether the surface can present, which a lost device test turns off (§6.3)
        bool m_valid;

        // the metrics the capture reads, which the surface reports (§6.3)
        albor::WindowMetrics m_metrics;

        // the raster that owns the context the interface requires, which no draw reaches (§6.2)
        std::unique_ptr<albor::software::SoftwareRenderSurface> m_surface;
    };
} // namespace

TEST(AutomationHost, ACaptureOfASurfaceWithNoPresentedFrameRefusesBeforeTheWait) {
    // arrange a surface that never presented and a render thread parked in one frame (§6.1, §6.3)
    albor::software::SoftwareRendererBackend backend;
    const albor::WindowMetrics metrics = albor::WindowMetrics::from_logical(albor::Size{8.0f, 8.0f}, 1.0f);
    const std::unique_ptr<albor::RenderSurface> surface = backend.create_surface(albor::NativeWindowHandle{}, metrics);
    ASSERT_NE(surface, nullptr);
    GatedRendererBackend gated;
    albor::RenderExecutor executor(&gated);
    const std::shared_ptr<const albor::FrameScene> scene = std::make_shared<const albor::FrameScene>(albor::FrameScene::from_primitives(metrics, albor::Color::rgb(0.0f, 0.0f, 0.0f), {}));
    ASSERT_TRUE(executor.submit(*surface, scene));
    gated.wait_until_arrived();
    int root = 0;
    const albor::dev::WindowBinding binding{.root = &root, .surface = surface.get(), .executor = &executor};
    // act the capture sees no presented frame, which it refuses before the settle (§6.3)
    const albor::automation::CapturedFrame frame = albor::automation::capture_window(binding, std::chrono::milliseconds(10));
    // assert the refusal names the missing frame rather than the budget, because the surface was refused first (§6.3)
    EXPECT_EQ(frame.error, "the window has not presented a frame at its current size");
    EXPECT_TRUE(frame.pixels.empty());
    // cleanup the parked frame is released, so the executor can stop (§6.1)
    gated.release();
    executor.flush();
}

TEST(AutomationHost, ACaptureThatReadsNothingRefusesTheFrame) {
    // arrange a surface that reports a presented frame yet hands back no bytes (§6.3)
    EmptyReadSurface surface(albor::WindowMetrics::from_logical(albor::Size{8.0f, 8.0f}, 1.0f));
    albor::RenderExecutor executor(nullptr);
    int root = 0;
    const albor::dev::WindowBinding binding{.root = &root, .surface = &surface, .executor = &executor};
    // act the capture settles at once and reads nothing (§6.3)
    const albor::automation::CapturedFrame frame = albor::automation::capture_window(binding, std::chrono::milliseconds(50));
    // assert the refusal names the missing frame rather than the budget, because the read returned early (§6.3)
    EXPECT_EQ(frame.error, "the window has not presented a frame at its current size");
    EXPECT_TRUE(frame.pixels.empty());
}

TEST(AutomationHost, ACaptureOfALostDeviceRefusesAfterTheSettle) {
    // arrange a surface that presented once but lost its device (§6.3)
    EmptyReadSurface surface(albor::WindowMetrics::from_logical(albor::Size{8.0f, 8.0f}, 1.0f), false);
    albor::RenderExecutor executor(nullptr);
    int root = 0;
    const albor::dev::WindowBinding binding{.root = &root, .surface = &surface, .executor = &executor};
    // act the capture settles at once and then sees the surface cannot present (§6.3)
    const albor::automation::CapturedFrame frame = albor::automation::capture_window(binding, std::chrono::milliseconds(50));
    // assert the refusal names the device rather than a frame or the budget (§6.3)
    EXPECT_EQ(frame.error, "the window cannot present a frame");
    EXPECT_TRUE(frame.pixels.empty());
}

TEST(AutomationHost, ACaptureWhoseReadExpiresAnswersTheBudget) {
    // arrange a surface whose read spends the whole budget without producing bytes (§6.3)
    EmptyReadSurface surface(albor::WindowMetrics::from_logical(albor::Size{8.0f, 8.0f}, 1.0f));
    surface.read_delay = std::chrono::milliseconds(40);
    albor::RenderExecutor executor(nullptr);
    int root = 0;
    const albor::dev::WindowBinding binding{.root = &root, .surface = &surface, .executor = &executor};
    // act a twenty millisecond budget expires during the read (§6.3)
    const albor::automation::CapturedFrame frame = albor::automation::capture_window(binding, std::chrono::milliseconds(20));
    // assert the expired read answers the budget refusal (§6.3)
    EXPECT_EQ(frame.error, "the window did not present a frame within the capture budget");
    EXPECT_TRUE(frame.pixels.empty());
}

TEST(AutomationHost, AZeroBudgetCaptureRefusesInsteadOfWaiting) {
    // arrange a presented surface and an idle executor (§6.3)
    albor::software::SoftwareRendererBackend backend;
    const albor::WindowMetrics metrics = albor::WindowMetrics::from_logical(albor::Size{8.0f, 8.0f}, 1.0f);
    const std::unique_ptr<albor::RenderSurface> surface = backend.create_surface(albor::NativeWindowHandle{}, metrics);
    ASSERT_NE(surface, nullptr);
    albor::RenderContext& frame = surface->begin_frame();
    frame.draw_rect(albor::Rect::from_origin_size(albor::Point{0.0f, 0.0f}, albor::Size{8.0f, 8.0f}), albor::Paint{.fill = albor::Color::rgb(0.1f, 0.2f, 0.8f)});
    surface->end_frame();
    albor::RenderExecutor executor(&backend);
    int root = 0;
    const albor::dev::WindowBinding binding{.root = &root, .surface = surface.get(), .executor = &executor};
    // act a zero budget leaves no time for the settle (§6.1, §6.3)
    const albor::automation::CapturedFrame shot = albor::automation::capture_window(binding, std::chrono::milliseconds(0));
    // assert the budget refusal, because an expired budget is never a wait (§6.3)
    EXPECT_EQ(shot.error, "the window did not present a frame within the capture budget");
    EXPECT_TRUE(shot.pixels.empty());
}

TEST(AutomationHost, AStalledCaptureAnswersARefusalWithoutWedgingThePump) {
    // arrange a presented surface and a render thread parked in a second frame, which is an occluded window (§6.1)
    albor::software::SoftwareRendererBackend backend;
    const albor::WindowMetrics metrics = albor::WindowMetrics::from_logical(albor::Size{8.0f, 8.0f}, 1.0f);
    const std::unique_ptr<albor::RenderSurface> surface = backend.create_surface(albor::NativeWindowHandle{}, metrics);
    ASSERT_NE(surface, nullptr);
    albor::RenderContext& frame = surface->begin_frame();
    frame.draw_rect(albor::Rect::from_origin_size(albor::Point{0.0f, 0.0f}, albor::Size{8.0f, 8.0f}), albor::Paint{.fill = albor::Color::rgb(0.1f, 0.2f, 0.8f)});
    surface->end_frame();
    GatedRendererBackend gated;
    albor::RenderExecutor executor(&gated);
    const std::shared_ptr<const albor::FrameScene> scene = std::make_shared<const albor::FrameScene>(albor::FrameScene::from_primitives(metrics, albor::Color::rgb(0.0f, 0.0f, 0.0f), {}));
    ASSERT_TRUE(executor.submit(*surface, scene));
    gated.wait_until_arrived();
    // act the host observes the window, which starts the endpoint and permits the capture (§10.3)
    int root = 0;
    albor::automation::AutomationHost& host = albor::automation::AutomationHost::instance();
    host.bind(albor::dev::WindowBinding{.root = &root, .surface = surface.get(), .executor = &executor, .has_tree = false});
    ASSERT_TRUE(host.running());
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    HostClient client = HostClient::connect_to(host.paths().socket);
    ASSERT_GE(client.fd, 0);
    // the handshake answers before the capture, because every request needs it (§10.3, AD-10)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + albor::core::Json(token).to_string() + "}}}";
    client.send(handshake);
    (void)client.read_line(host);
    // act the first capture waits its budget and answers a refusal (§6.1, §6.3)
    client.send("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"capture.screenshot\",\"arguments\":{}}}");
    const std::optional<albor::core::Json> first = albor::core::Json::parse(client.read_line(host));
    // assert the refusal states the budget, because the parked frame never settles (§6.3)
    ASSERT_TRUE(first.has_value());
    const albor::core::Json* first_error = first->member("error");
    ASSERT_NE(first_error, nullptr);
    EXPECT_EQ(first_error->member("message")->as_string(), "the window did not present a frame within the capture budget");
    // act a second capture arrives while the frame is still parked, which must not wedge the pump (§6.3)
    client.send("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"capture.screenshot\",\"arguments\":{}}}");
    const std::optional<albor::core::Json> second = albor::core::Json::parse(client.read_line(host));
    // assert the second capture answers the same refusal, because the pump returned again (§6.3)
    ASSERT_TRUE(second.has_value());
    const albor::core::Json* second_error = second->member("error");
    ASSERT_NE(second_error, nullptr);
    EXPECT_EQ(second_error->member("message")->as_string(), "the window did not present a frame within the capture budget");
    // cleanup the parked frame is released and the binding stops the endpoint (§6.1, §10.3)
    gated.release();
    host.unbind(&root);
}

TEST(AutomationHost, AScreenshotCrossesTheSocketAsAnImage) {
    // arrange a real surface holding one presented frame, which is what a capture reads (§6.3)
    albor::software::SoftwareRendererBackend backend;
    const albor::WindowMetrics metrics = albor::WindowMetrics::from_logical(albor::Size{8.0f, 8.0f}, 1.0f);
    const std::unique_ptr<albor::RenderSurface> surface = backend.create_surface(albor::NativeWindowHandle{}, metrics);
    ASSERT_NE(surface, nullptr);
    albor::RenderContext& frame = surface->begin_frame();
    frame.draw_rect(albor::Rect::from_origin_size(albor::Point{0.0f, 0.0f}, albor::Size{8.0f, 8.0f}), albor::Paint{.fill = albor::Color::rgb(0.1f, 0.2f, 0.8f)});
    surface->end_frame();
    albor::RenderExecutor executor(&backend);
    // act the host observes the surface, which starts the endpoint and permits the capture (§10.3)
    int root = 0;
    albor::automation::AutomationHost& host = albor::automation::AutomationHost::instance();
    host.bind(albor::dev::WindowBinding{.root = &root, .surface = surface.get(), .executor = &executor, .has_tree = false});
    ASSERT_TRUE(host.running());
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    HostClient client = HostClient::connect_to(host.paths().socket);
    ASSERT_GE(client.fd, 0);
    // act the client handshakes, lists the surface and asks for a screenshot (§10.3, AD-20)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + albor::core::Json(token).to_string() + "}}}";
    client.send(handshake);
    const std::string initialized = client.read_line(host);
    client.send("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
    const std::string listing = client.read_line(host);
    client.send("{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"capture.screenshot\",\"arguments\":{}}}");
    const std::string answered = client.read_line(host);
    // assert the handshake was accepted, because a refused one explains every later failure (§10.3, AD-10)
    const std::optional<albor::core::Json> init_reply = albor::core::Json::parse(initialized);
    ASSERT_TRUE(init_reply.has_value());
    EXPECT_EQ(init_reply->member("error"), nullptr);
    // the host permits the four name families, so the count follows them rather than a literal (§10.3, AD-10)
    const std::size_t expected = albor::automation::semantic_command_names().size() + albor::automation::command_command_names().size() + albor::automation::capture_command_names().size() + albor::automation::input_command_names().size();
    // assert the default surface lists every permitted tool, which is what the host advertises (§10.3, AD-10)
    const std::optional<albor::core::Json> list_reply = albor::core::Json::parse(listing);
    ASSERT_TRUE(list_reply.has_value());
    const albor::core::Json* tools = list_reply->member("result")->member("tools");
    ASSERT_NE(tools, nullptr);
    EXPECT_EQ(tools->as_array().size(), expected);
    // assert the capture answered an image block, which is what a png is on this protocol (§10.3)
    const std::optional<albor::core::Json> call_reply = albor::core::Json::parse(answered);
    ASSERT_TRUE(call_reply.has_value());
    const albor::core::Json* content = call_reply->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    const albor::core::Json& block = content->as_array().at(0);
    EXPECT_EQ(block.member("type")->as_string(), "image");
    EXPECT_EQ(block.member("mimeType")->as_string(), "image/png");
    // act the base64 is decoded, which is the only form an image block carries (§10.3)
    const std::string encoded = block.member("data")->as_string();
    ASSERT_GT(encoded.size(), 8U);
    std::string png;
    for (std::size_t at = 0; at + 3 < encoded.size(); at += 4) {
        // every four characters carry three bytes, which the alphabet fixes (§10.3)
        std::uint32_t group = 0;
        for (std::size_t index = 0; index < 4; index++) {
            const char symbol = encoded[at + index];
            const std::uint32_t value = symbol >= 'A' && symbol <= 'Z' ? static_cast<std::uint32_t>(symbol - 'A') : symbol >= 'a' && symbol <= 'z' ? static_cast<std::uint32_t>(symbol - 'a' + 26) : symbol >= '0' && symbol <= '9' ? static_cast<std::uint32_t>(symbol - '0' + 52) : symbol == '+' ? 62U : 63U;
            group = (group << 6) | value;
        }
        png.push_back(static_cast<char>((group >> 16) & 0xFFU));
        png.push_back(static_cast<char>((group >> 8) & 0xFFU));
        png.push_back(static_cast<char>(group & 0xFFU));
    }
    // assert the decoded bytes open with the png signature, which no other answer would carry (ISO 15948)
    ASSERT_GE(png.size(), 8U);
    EXPECT_EQ(static_cast<std::uint8_t>(png[0]), 0x89U);
    EXPECT_EQ(png.substr(1, 3), "PNG");
    // cleanup the binding releases the endpoint, which the next test starts again (§10.3)
    host.unbind(&root);
}

TEST(AutomationHost, ACaptureAnswersOnALaterPump) {
    // arrange a real surface holding one presented frame, which is what a capture reads (§6.3)
    albor::software::SoftwareRendererBackend backend;
    const albor::WindowMetrics metrics = albor::WindowMetrics::from_logical(albor::Size{64.0f, 64.0f}, 1.0f);
    const std::unique_ptr<albor::RenderSurface> surface = backend.create_surface(albor::NativeWindowHandle{}, metrics);
    ASSERT_NE(surface, nullptr);
    albor::RenderContext& frame = surface->begin_frame();
    frame.draw_rect(albor::Rect::from_origin_size(albor::Point{0.0f, 0.0f}, albor::Size{64.0f, 64.0f}), albor::Paint{.fill = albor::Color::rgb(0.1f, 0.2f, 0.8f)});
    surface->end_frame();
    albor::RenderExecutor executor(&backend);
    // act the host observes the surface, which starts the endpoint and permits the capture (§10.3)
    int root = 0;
    albor::automation::AutomationHost& host = albor::automation::AutomationHost::instance();
    host.bind(albor::dev::WindowBinding{.root = &root, .surface = surface.get(), .executor = &executor, .has_tree = false});
    ASSERT_TRUE(host.running());
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    HostClient client = HostClient::connect_to(host.paths().socket);
    ASSERT_GE(client.fd, 0);
    // the handshake is answered before the capture, because every request needs it (§10.3, AD-10)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + albor::core::Json(token).to_string() + "}}}";
    client.send(handshake);
    (void)client.read_line(host);
    // act the client asks for the default png, which the worker must encode off the ui thread (§6.1)
    client.send("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"capture.screenshot\",\"arguments\":{}}}");
    host.pump();
    // assert the first pump dispatched the capture without encoding it, because a synchronous encoder answers now (§6.1)
    EXPECT_FALSE(client.try_read_line().has_value());
    // the deadline keeps a worker that never finishes from hanging the suite (§2.2)
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    std::optional<std::string> answered;
    while (!answered && std::chrono::steady_clock::now() < deadline) {
        // the next pass polls the worker, which is what lets the ui thread return without the encode (§6.1)
        host.pump();
        answered = client.try_read_line();
    }
    // assert the deferred image reply arrives, which is the answer the client reads (§10.3)
    ASSERT_TRUE(answered.has_value());
    const std::optional<albor::core::Json> reply = albor::core::Json::parse(*answered);
    ASSERT_TRUE(reply.has_value());
    const albor::core::Json* content = reply->member("result")->member("content");
    ASSERT_NE(content, nullptr);
    ASSERT_EQ(content->as_array().size(), 1U);
    EXPECT_EQ(content->as_array().at(0).member("type")->as_string(), "image");
    // cleanup the binding releases the endpoint, which the next test starts again (§10.3)
    host.unbind(&root);
}

TEST(AutomationHost, AQueuedReplySurvivesTheStopOfTheLastWindow) {
    // arrange a root the host observes, which is the window a close ends (§10.3)
    int root = 0;
    albor::automation::AutomationHost& host = albor::automation::AutomationHost::instance();
    host.bind(albor::dev::WindowBinding{.root = &root});
    ASSERT_TRUE(host.running());
    // the token the client presents is the one the transport published (§10.3, AD-10)
    std::ifstream token_file(host.paths().token);
    std::string token;
    std::getline(token_file, token);
    ASSERT_FALSE(token.empty());
    HostClient client = HostClient::connect_to(host.paths().socket);
    ASSERT_GE(client.fd, 0);
    // the handshake is answered before the window closes, so the conversation is live (§10.3, AD-20)
    const std::string handshake = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"_meta\":{\"albor/token\":" + albor::core::Json(token).to_string() + "}}}";
    client.send(handshake);
    (void)client.read_line(host);
    // act the last request is served, and the last window closes before the client reads the reply (§10.3)
    client.send("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
    host.pump();
    host.unbind(&root);
    // assert the reply outlived the stop, because the closed socket still delivers what it buffered (§10.3)
    const std::optional<albor::core::Json> reply = albor::core::Json::parse(client.read_line(host));
    ASSERT_TRUE(reply.has_value());
    const albor::core::Json* result = reply->member("result");
    ASSERT_NE(result, nullptr);
    EXPECT_NE(result->member("tools"), nullptr);
}
