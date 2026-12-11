#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "albor/application/application.h"
#include "albor/commands/command.h"
#include "albor/commands/shortcut.h"
#include "albor/widgets/menu.h"
#include "albor/widgets/menu_item.h"
#include "examples/chart/waveform_widget.h"

int main() {
    // the application owns the native loop, the window registry and the task dispatcher (§4.1)
    albor::Application& application = albor::Application::instance();
    // the window opens with the example title and the documented 800 by 600 size (§5.1)
    albor::WindowOptions options;
    options.title = "Albor \xE2\x80\x94 Chart";
    options.size = albor::Size{800.0f, 600.0f};
    // the manifest glue generated the facade, which the hand written widget implements (§11.2, AD-17)
    albor::WaveformWidget* widget = nullptr;
    const albor::WindowHandle handle = application.create_window(options, widget);
    // a window that could not be created leaves nothing to present (§5.1)
    if (!handle.valid() || widget == nullptr) {
        std::fprintf(stderr, "chart: the window could not be created\n");
        return 1;
    }
    // the chart menu presents one shared command per row, which is the action object three consumers bind (§18.1)
    albor::CommandRegistry& commands = application.commands();
    const std::unique_ptr<albor::Command> zoom_in = commands.declare("chart.zoom_in", "Zoom In");
    zoom_in->set_action([](const albor::CommandInvocation&) { std::printf("chart: zoom in\n"); });
    const std::unique_ptr<albor::Command> zoom_out = commands.declare("chart.zoom_out", "Zoom Out");
    zoom_out->set_action([](const albor::CommandInvocation&) { std::printf("chart: zoom out\n"); });
    // the command stays visible while it is disabled, which is the state the menu row presents (§18.2)
    zoom_out->set_enabled(false);
    const std::unique_ptr<albor::Command> reset = commands.declare("chart.reset_view", "Reset View");
    reset->set_action([](const albor::CommandInvocation&) { std::printf("chart: reset view\n"); });
    // the accelerator table spells the rows, which is the one display rule the menu follows (§18.5)
    (void)commands.bind_shortcut(albor::Shortcut{.key = albor::Key::One, .modifiers = albor::Modifiers{.command = true}}, "chart.zoom_in");
    (void)commands.bind_shortcut(albor::Shortcut{.key = albor::Key::Two, .modifiers = albor::Modifiers{.command = true}}, "chart.zoom_out");
    (void)commands.bind_shortcut(albor::Shortcut{.key = albor::Key::Zero, .modifiers = albor::Modifiers{.command = true}}, "chart.reset_view");
    // the popup is rebuilt fresh on every request, because the platform caches an anchor and an extent (§5.1)
    albor::WindowHandle context_popup{};
    widget->set_on_context_menu([&application, widget, &commands, &context_popup, &zoom_in, &zoom_out, &reset](albor::Point point) {
        // a stale surface is released first, so a second request opens at the new point (§5.1)
        if (context_popup.valid())
            application.destroy_popup(context_popup);
        // the card hangs from the requested point, which is the anchor the owner reports (§8.3)
        const albor::Point anchor{.x = widget->bounds().x + point.x, .y = widget->bounds().y + point.y};
        context_popup = application.open_popup(
            *widget, albor::Rect::from_origin_size(anchor, albor::Size{1.0f, 1.0f}), albor::Size{220.0f, 190.0f},
            [&application, &commands, &context_popup, &zoom_in, &zoom_out, &reset](albor::BindingEngine& engine, albor::TextEngine& text) -> std::unique_ptr<albor::UiNode> {
                auto menu = std::make_unique<albor::Menu>(&engine, &text);
                // a chosen leaf closes the whole popup, while a branch keeps it open (§18.3)
                menu->set_on_activating([&application, &context_popup] { application.close_popup(context_popup); });
                // the command rows take their accelerators from the table, which is the shared display rule (§18.5)
                menu->add_item(*zoom_in, &commands.shortcuts());
                menu->add_item(*zoom_out, &commands.shortcuts());
                menu->add_separator();
                // the nested branch proves the cascade, which the menu places beside its row (§18.2)
                albor::Menu& more = menu->add_submenu("More");
                more.add_item(*reset, &commands.shortcuts());
                // the check row keeps its state visible while the menu is open (§8.4)
                albor::MenuItem& grid = menu->add_item("Show Grid");
                grid.set_checkable(true);
                grid.set_checked(true);
                return menu;
            },
            albor::Color::rgba(0.0f, 0.0f, 0.0f, 0.0f), [] {});
    });
    // the generated signal slot is wired here, which is how a host reacts to a selection (§11.2)
    widget->set_on_selection_changed([](float time_pos) { std::printf("chart: selection at %.1fs\n", time_pos); });
    // a timer pushes a new snapshot and raises the selection signal, which the generated facade publishes (§4.2, §11.2)
    int tick = 0;
    const albor::TimerHandle ticker = application.timers().schedule_repeating(
        [widget, &tick] {
            // the samples describe one swipe of the synthetic controller, which is the data slot contract (§13.2)
            std::vector<float> samples;
            for (int index = 0; index < 64; ++index)
                samples.push_back(static_cast<float>(std::sin(static_cast<double>(tick) / 4.0 + static_cast<double>(index) / 8.0)));
            // the immutable snapshot crosses into the widget, which is how the data type travels (§13.2)
            widget->set_data(std::make_shared<const albor::WaveformData>(albor::WaveformData{.samples = std::move(samples)}));
            // the selection lands at the current time position, which the wired slot prints (§11.2)
            widget->raise_selection(static_cast<float>(tick) / 2.0f);
            ++tick;
        },
        std::chrono::milliseconds(500));
    // the handle is what a shutdown would cancel, so it is kept rather than dropped (§4.2)
    if (!application.timers().scheduled(ticker))
        std::fprintf(stderr, "chart: the ticker was not registered\n");
    std::printf("chart: running, a new waveform and selection arrive every 500ms\n");
    std::printf("chart: WaveformWidget generated from chart.ui-manifest, implemented by waveform_widget.cpp (§11.2, AD-17)\n");
    // the loop blocks until the window closes, which is what ends the application (§4.1)
    return application.run();
}
