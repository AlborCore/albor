#include <cstdio>
#include <string>

#include "albor/application/application.h"
#include "albor_embedded_icons.h"

int main() {
    // the application owns the native loop and the window registry (§4.1)
    albor::Application& application = albor::Application::instance();
    // the build's icon and identity are applied before the first window, which every window inherits (§5.1, §5.3)
    application.set_application_icon(albor::generated::application_icon());
    application.set_application_id(std::string(albor::generated::APPLICATION_ID));
    // the window opens with the documented title and the documented 640 by 400 size (§5.1)
    albor::WindowOptions options;
    options.title = "Albor \xE2\x80\x94 Application Icon";
    options.size = albor::Size{640.0f, 400.0f};
    // the window draws a hand owned scene, so no tree is built for it (§6.1)
    albor::MainWindowConfig config;
    config.background = albor::Color::rgb(0.06f, 0.07f, 0.09f);
    // the application builds the surface, the render thread and the frame plumbing (§6.1)
    const albor::WindowHandle handle = application.create_window(options, albor::RootBuilder{}, config);
    // a window that could not be created leaves nothing to present (§5.1)
    if (!handle.valid()) {
        std::fprintf(stderr, "app-icon: the window could not be created\n");
        return 1;
    }
    // the loop blocks until the window closes, which ends the application (§4.1)
    return application.run();
}
