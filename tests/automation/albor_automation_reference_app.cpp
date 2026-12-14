#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "albor/application/application.h"
#include "albor/application/window_stage.h"
#include "albor/commands/command.h"
#include "albor/platform/headless/headless_event_loop.h"
#include "albor/render/render-software/software_renderer_backend.h"
#include "albor/style/theme.h"
#include "albor/style/theme_builder.h"
#include "albor/text/text_engine.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_item.h"
#include "albor/window/platform_window_factory.h"
#include "todo/todo.h"
#include "widget_form.h"

namespace
{
    // the fixed advance double gives the sample controls a measurable area (§9.1)
    class TestTextEngine final : public albor::TextEngine
    {
    public:
        // one byte contributes this advance in logical pixels (§9.1)
        static constexpr float ADVANCE = 10.0f;

        // every synthesized run reports this height (§9.1)
        static constexpr float HEIGHT = 16.0f;

        // measure forwards to the explicit overload with the default size (§9.1)
        [[nodiscard]] albor::TextLayout measure(std::string_view text, float max_width) const override { return measure(text, max_width, DEFAULT_FONT_SIZE); }

        // shape one glyph per byte, which is enough to lay out the sample (§9.1)
        [[nodiscard]] albor::TextLayout measure(std::string_view text, float max_width, float font_size) const override {
            if (text.empty())
                return albor::TextLayout{};
            albor::ShapedRun::Line line;
            line.origin = albor::Point{.x = 0.0f, .y = HEIGHT * 0.8f};
            line.start_byte = 0;
            line.end_byte = text.size();
            line.ascent = HEIGHT * 0.8f;
            line.descent = HEIGHT * 0.2f;
            for (const char character : text)
                line.glyphs.push_back(albor::ShapedGlyph{.id = static_cast<std::uint32_t>(character), .position = albor::Point{.x = static_cast<float>(line.glyphs.size()) * ADVANCE, .y = 0.0f}, .cluster = static_cast<std::uint32_t>(line.glyphs.size())});
            const float advanced = static_cast<float>(text.size()) * ADVANCE;
            line.width = advanced;
            return albor::TextLayout{.run = albor::ShapedRun::make({std::move(line)}, font_size), .size = albor::Size{.width = max_width > 0.0f ? std::min(advanced, max_width) : advanced, .height = HEIGHT}, .ascent = HEIGHT * 0.8f, .descent = HEIGHT * 0.2f};
        }

        // the application checks readiness before laying out a tree (§9.1)
        [[nodiscard]] bool ready() const override { return true; }
    };

    // the scope installs the portable double stack for this process (§5.3, §10.3)
    class InstalledScope
    {
    public:
        InstalledScope() {
            albor::set_text_engine_factory([] { return std::make_unique<TestTextEngine>(); });
            albor::software::install_software_renderer_backend();
            albor::headless::install_headless_platform();
        }

        ~InstalledScope() {
            albor::set_text_engine_factory(nullptr);
            albor::set_renderer_backend_factory(nullptr);
            albor::set_platform_window_factory(nullptr);
            albor::set_platform_event_loop_factory(nullptr);
        }

        InstalledScope(const InstalledScope&) = delete;
        InstalledScope& operator=(const InstalledScope&) = delete;
    };
} // namespace

int main(int argc, char** argv) {
    // the scope keeps every factory alive for the whole process (§5.3)
    InstalledScope scope;
    // the application owns the loop, the window registry and the host timer (§4.1, §10.3)
    albor::Application& application = albor::Application::instance();
    // the generated form is the tree the reference compatibility flow addresses (§11.3, §16)
    albor::WidgetForm* form = nullptr;
    // the window size matches the form the in-process suite builds (§8.2)
    albor::WindowOptions options;
    options.title = "Albor Automation Reference";
    options.size = albor::Size{420.0f, 840.0f};
    // create_window binds the tree to the automation host through the dev hook (§10.3, §12.1)
    const albor::WindowHandle handle = application.create_window(options, form);
    if (!handle.valid() || form == nullptr) {
        std::fprintf(stderr, "reference: the window could not be created\n");
        return 1;
    }
    // the sample todos give the form the rows the documented flow reads (§16)
    form->set_todos(std::vector<albor::Todo>{albor::Todo{.key = "t01", .title = "Buy groceries"}, albor::Todo{.key = "t02", .title = "Walk the dog"}});
    // the exit command closes the only window, which is the close the automation client drives (§10.3)
    const std::unique_ptr<albor::Command> exit_command = application.commands().declare("test.exit", "Exit");
    // the action tears the window down, which ends the host session from inside the serve (§10.3)
    exit_command->set_action([&application, handle](const albor::CommandInvocation&) { (void)application.destroy_window(handle); });
    // the popup commands drive the floating card a client captures through the automation host (§5.2, §10.3)
    const albor::Theme popup_theme = albor::ThemeBuilder::light(albor::Accents{});
    // the row gives the card a menu row, which is what the popup presents (§18.2)
    const std::unique_ptr<albor::Command> popup_item = application.commands().declare("test.popup.item", "Popup item");
    // the invoked label is the observable effect a semantic activation produces (§18.3, §10.3)
    popup_item->set_action([&popup_item](const albor::CommandInvocation&) { popup_item->set_label("Popup item invoked"); });
    // the popup handle is retained, because a later command reopens or repaints the same surface (§5.1)
    albor::WindowHandle popup;
    // the builder hands the host the card the visual suite reads (§5.1)
    const albor::PopupRootBuilder popup_builder = [&popup_theme, &popup_item](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
        auto menu = std::make_unique<albor::Menu>(&engine, &text);
        menu->set_theme(&popup_theme);
        // the author id is the only selector automation offers, so the row carries one (AD-11)
        albor::MenuItem& item = menu->add_item(*popup_item);
        item.set_explicit_id("popup_item");
        // the branch gives the active tree an expanded row, which the client can drive (AD-11, §18.2)
        albor::Menu& more = menu->add_submenu("More", "popup_more");
        albor::MenuItem& zoom = more.add_item("Zoom In", "popup_zoom");
        zoom.set_on_activate([] {});
        // the marked row gives the active tree a check state, which the client reads as a value (§8.4, §10.1)
        albor::MenuItem& grid = menu->add_item("Grid", "popup_grid");
        grid.set_checkable(true);
        grid.set_checked(true);
        return menu;
    };
    // opening the popup is the command the client invokes before it captures the card (§10.3)
    const std::unique_ptr<albor::Command> popup_command = application.commands().declare("test.popup", "Popup");
    popup_command->set_action([&application, handle, &popup, &popup_builder, &popup_theme](const albor::CommandInvocation&) {
        if (popup.valid()) {
            application.show_popup(popup);
            return;
        }
        popup = application.open_popup(*application.root(handle), albor::Rect::from_origin_size(albor::Point{40.0f, 40.0f}, albor::Size{120.0f, 24.0f}), albor::Size{200.0f, 120.0f}, popup_builder, popup_theme.palette().panel_background[0], [] {});
    });
    // closing the popup is what returns the semantic tree to the sample form (§5.1, §10.3)
    const std::unique_ptr<albor::Command> popup_close = application.commands().declare("test.popup.close", "Close popup");
    popup_close->set_action([&application, &popup](const albor::CommandInvocation&) {
        if (popup.valid())
            application.close_popup(popup);
    });
    // rewriting the popup clear is the regression the visual suite proves stays transparent (§5.2)
    const std::unique_ptr<albor::Command> popup_background = application.commands().declare("test.popup.background", "Popup background");
    popup_background->set_action([&application, &popup](const albor::CommandInvocation&) {
        if (popup.valid())
            application.set_window_background(popup, albor::Color::rgb(0.9f, 0.2f, 0.2f));
    });
    // the frame counter lets the visual suite prove the rewrite reached the popup surface (§5.2, §6.1)
    const std::unique_ptr<albor::Command> popup_frames = application.commands().declare("test.popup.frames", "Popup frames");
    // the first frame arranges the tree and binds the window to the host (§6.1, §10.3)
    application.pump();
    // the stop file lets the client end the process and remove the host directory cleanly (§10.3)
    const std::filesystem::path stop = argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path();
    while (true) {
        // a stop file ends the loop after the current frame (§4.1)
        if (!stop.empty() && std::filesystem::exists(stop))
            break;
        // each pump fires the host's repeating serve timer on the ui thread (§6.1, §10.3)
        application.pump();
        // the published label names the popup frames a capture can see, which the visual suite waits on (§5.2)
        const albor::WindowStage* popup_stage = popup.valid() ? application.stage(popup) : nullptr;
        popup_frames->set_label(popup_stage != nullptr ? std::to_string(popup_stage->frame_count()) : std::string("0"));
        // the exit command closed the only window, which ends the fixture with it (§10.3)
        if (application.window_count() == 0)
            break;
        // the headless loop has no display link, so the wait is explicit (§4.3)
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    // a live window is destroyed, which unbinds the tree and stops the host endpoint (§5.2, §10.3)
    if (application.window_count() > 0)
        (void)application.destroy_window(handle);
    // one last pump applies the deferred destruction (§4.2)
    application.pump();
    return 0;
}
