# the unit tests of every module, which mirror the source tree layout (STYLE-GUIDE.md)

# gather cpp sources (all platforms), without recursing: a suite that reaches a module only some configurations build
# lives in conditional/ and is added under its own condition below. recursing here once compiled every conditional
# suite unconditionally, which failed the release link on symbols the release link does not have (AD-10)
file(GLOB CPP_SOURCES "./*.cpp")

# the build-scope fixture only feeds a scripted check, so it never joins the test binary (§14.3)
list(FILTER CPP_SOURCES EXCLUDE REGEX "/scope/")

# a tree without a single suite has nothing to build, which is reported rather than silently ignored
if(NOT CPP_SOURCES)
    message(STATUS "albor-tests: no unit suite is present in this tree")
    return()
endif()

find_package(GTest CONFIG REQUIRED)

# the public consumer targets are part of the build contract, so a configure that loses one fails here (§3.3, AD-19)
if(APPLE OR WIN32)
    foreach(required_target albor albor-blend2d albor-platform-auto albor-text-auto)
        if(NOT TARGET ${required_target})
            message(FATAL_ERROR "albor-tests: the public target ${required_target} is missing")
        endif()
    endforeach()
    get_target_property(albor_links albor INTERFACE_LINK_LIBRARIES)
    foreach(required_link albor-platform-auto albor-text-auto albor-layout albor-widgets albor-accessibility albor-i18n albor-render-albor-auto)
        if(NOT required_link IN_LIST albor_links)
            message(FATAL_ERROR "albor-tests: the public albor target does not carry ${required_link}")
        endif()
    endforeach()
    get_target_property(blend2d_links albor-blend2d INTERFACE_LINK_LIBRARIES)
    if(NOT albor-render-blend2d-auto IN_LIST blend2d_links)
        message(FATAL_ERROR "albor-tests: the public albor-blend2d target does not carry albor-render-blend2d-auto")
    endif()
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (ALBOR_WAYLAND_FOUND OR ALBOR_X11_FOUND) AND TARGET albor-render-blend2d-auto)
    # the linux umbrella pairs the wayland platform with vulkan where it exists, and blend2d otherwise (§3.3, AD-19)
    set(albor_umbrella_render albor-render-blend2d-auto)
    if(ALBOR_VULKAN_FOUND)
        set(albor_umbrella_render albor-render-albor-auto)
    endif()
    foreach(required_target albor albor-blend2d albor-platform-auto albor-text-auto)
        if(NOT TARGET ${required_target})
            message(FATAL_ERROR "albor-tests: the public target ${required_target} is missing")
        endif()
    endforeach()
    get_target_property(albor_links albor INTERFACE_LINK_LIBRARIES)
    foreach(required_link albor-platform-auto albor-text-auto albor-layout albor-widgets albor-accessibility albor-i18n ${albor_umbrella_render})
        if(NOT required_link IN_LIST albor_links)
            message(FATAL_ERROR "albor-tests: the public albor target does not carry ${required_link}")
        endif()
    endforeach()
    get_target_property(blend2d_links albor-blend2d INTERFACE_LINK_LIBRARIES)
    if(NOT albor-render-blend2d-auto IN_LIST blend2d_links)
        message(FATAL_ERROR "albor-tests: the public albor-blend2d target does not carry albor-render-blend2d-auto")
    endif()
endif()

# create the test binary from the gathered suites, which link into one executable (STYLE-GUIDE.md)
add_executable(albor-tests ${CPP_SOURCES})

# the codegen depfile writer is a tool unit the suites exercise directly, so it compiles into the runner (§14.2)
target_sources(albor-tests PRIVATE "${ALBOR_SOURCE_DIR}/tools/albor-codegen/depfile.cpp")

# the tests reach the framework through the project root, which is where the module includes point (§3.5)
target_include_directories(albor-tests PRIVATE ${ALBOR_SOURCE_DIR})
target_compile_features(albor-tests PRIVATE cxx_std_20)

# the ofl test font ships in the tree, so a suite that uses it has a carried font no host must supply (§15, AD-34, #92)
target_compile_definitions(albor-tests PRIVATE ALBOR_TEST_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fonts/Inter-Regular.ttf" ALBOR_TEST_FONT_FAMILY="Inter")

# the footprint probe measures the instrumented build, whose coverage counters dominate the signal (§2.2, §6.3)
if(ALBOR_COVERAGE)
    target_compile_definitions(albor-tests PRIVATE ALBOR_COVERAGE=1)
endif()

# the ofl hebrew test font ships beside it, so the rtl checks reach a real face on every host (§9.2, AD-34)
target_compile_definitions(albor-tests PRIVATE ALBOR_TEST_RTL_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fonts/NotoSansHebrew-Regular.ttf" ALBOR_TEST_RTL_FONT_FAMILY="Noto Sans Hebrew")

# the ofl lato faces ship as one family at two weights, so a weight selection has two real faces to choose (§9.1, AD-34)
target_compile_definitions(albor-tests PRIVATE ALBOR_TEST_WEIGHT_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fonts/Lato-Regular.ttf" ALBOR_TEST_BOLD_FONT_PATH="${CMAKE_CURRENT_SOURCE_DIR}/fonts/Lato-Bold.ttf" ALBOR_TEST_WEIGHT_FONT_FAMILY="Lato")

# the dual-engine corpus source is compiled into a facade and serialized at test time, so the path is named here (§16)
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_panel.ui")

# the control corpus source widens the same comparison past the panel, so the path is named here too (§16)
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_CONTROLS_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_controls.ui")
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_TABS_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_tabs.ui")
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_CHOICES_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_choices.ui")
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_IMAGE_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_image.ui")

# the grid corpus proves the written shape resolves the same way through the compiled and dev paths (§8.2, §16)
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_GRID_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_grid.ui")

# the dialog corpus proves the two dialog key roles resolve the same way through both paths (§8.3, §16)
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_DIALOG_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_dialog.ui")

# the mixed direction corpus proves a bidi literal resolves the same way through both paths (§9.2, §16)
target_compile_definitions(albor-tests PRIVATE ALBOR_DUAL_ENGINE_BIDI_UI="${CMAKE_CURRENT_SOURCE_DIR}/vectors/dual_engine_bidi.ui")

# the asset fixtures live together, so a generator suite resolves an embedded image from a carried png (§6.4)
target_compile_definitions(albor-tests PRIVATE ALBOR_TEST_VECTORS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/vectors")

# the exported include root, so a generator suite proves an emitted include names the folder it resolves through (§3.5, AD-19)
target_compile_definitions(albor-tests PRIVATE ALBOR_FRAMEWORK_INCLUDE_DIR="${PROJECT_SOURCE_DIR}/albor")

# the tests link the framework modules and nothing platform specific, so they run without a window server (§3.2)
#
# only the modules that are not already re-exported are named here. albor-preview publishes albor-widgets,
# albor-layout and albor-i18n, albor-application publishes albor-input, and albor-widgets publishes
# albor-style and the row model a list owns, so naming those again would reach the linker twice and produce a
# duplicate library warning. Their closure already carries albor-core, albor-window, albor-runtime, albor-render,
# albor-animation, albor-text and albor-ui (§3.2)
#
# GTest::gtest_main already publishes GTest::gtest as part of its interface, so naming gtest here as
# well would hand the linker the same archive twice. Naming only the entry point keeps one copy (§2.2)
#
# albor-manifest is named by the language server, which resolves the manifest a client configures, so
# its archive reaches this link through that module and naming it again would hand the linker the same
# archive twice. Nothing inside core, ui or render may reach it, because a production build links no
# parser and no interpreter (AD-01, §2.1, §11.2)
#
# albor-alloc-probe is linked because the binary counts its heap traffic, which is how a steady state frame and a
# cached measure are measured rather than assumed (§2.2). A shipping build never links it, so the probe is excluded
# at link time instead of behind a flag, which is the rule of AD-04 (§2.3)
#
# albor-resources is not named here, because every render and text module that builds on it hands it to the final
# link already. Naming it again would put the same archive on the link line twice, which the linker ignores (§3.2)
target_link_libraries(albor-tests PRIVATE albor-render-software albor-platform-headless albor-text-harfbuzz albor-accessibility albor-language-server albor-preview albor-alloc-probe albor-render-blend2d albor-render-albor GTest::gtest_main)

if(ALBOR_DEV)
    target_sources(albor-tests PRIVATE "./conditional/devrt.test.cpp")
    target_link_libraries(albor-tests PRIVATE albor-devrt)
    target_sources(albor-tests PRIVATE "./conditional/inspector.test.cpp")
    target_link_libraries(albor-tests PRIVATE albor-inspector)
endif()

if(APPLE)
    # the accessibility suite walks the application kit hierarchy the macos bridge publishes into, because the
    # role mapping is only reachable once the bridge hands its tree to that hierarchy (§10.2, AD-16). the suite is
    # an objective c++ source and links the framework itself, because the bridge keeps its platform link private (§3.2)
    target_sources(albor-tests PRIVATE "./conditional/accessibility_role.test.macos.mm")
    set_source_files_properties("./conditional/accessibility_role.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(albor-tests PRIVATE "-framework AppKit" "-framework Foundation")

    # the popup suite drives the appkit window adapter directly, because the popup shape is a native appkit surface
    # (§5.1, AD-16). the adapter is linked plain rather than through its -auto interface, because only the whole-archive
    # form pulls both platform_install units and collides on albor_platform_marker; the plain link pulls the window
    # unit on demand and installs nothing, which the suite does not need because it calls the create factory directly
    target_sources(albor-tests PRIVATE "./conditional/platform_window_popup.test.macos.mm")
    set_source_files_properties("./conditional/platform_window_popup.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(albor-tests PRIVATE albor-platform-macos)

    # the clipboard suite drives the appkit pasteboard behind the installed factory, because the contract is
    # only proven against the native surface (§3.5, BDG-10). the adapter is linked plain for the reason the
    # popup suite gives: the suite installs the clipboard factory itself, so no whole archive marker collides
    target_sources(albor-tests PRIVATE "./conditional/clipboard.test.macos.mm")
    set_source_files_properties("./conditional/clipboard.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

    # the shared contract suite proves the same observable contract against the native surface, which the platform
    # suite's mechanics alone do not assert (§3.5, BDG-10). it installs the clipboard factory itself, so no whole
    # archive marker collides with the plain platform link the suites above use
    target_sources(albor-tests PRIVATE "./conditional/clipboard_contract.test.cpp")

    # the icon suite drives the appkit window factory, because the application image is the only native icon surface (§5.1, AD-16)
    target_sources(albor-tests PRIVATE "./conditional/platform_window_icon.test.macos.mm")
    set_source_files_properties("./conditional/platform_window_icon.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

    # the input suite drives the appkit window adapter's pointer path, because a button-less move and the
    # departure are native appkit surfaces a double cannot prove (§8.3, AD-16). it links the adapter plain for
    # the same reason the popup suite does: the create factory is all it calls, so no platform install collides
    target_sources(albor-tests PRIVATE "./conditional/platform_window_input.test.macos.mm")
    set_source_files_properties("./conditional/platform_window_input.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

    # the dialog teardown suite drives a parented dialog end to end, because the appkit display cycle crash of #150
    # only reproduces through the application, its pump and the real window factory (§5.1, §5.2, AD-16)
    target_sources(albor-tests PRIVATE "./conditional/platform_window_dialog.test.macos.mm")
    set_source_files_properties("./conditional/platform_window_dialog.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")

    # the platform font suite drives the core text resolver and the sfnt it hands over, which is the apple half (§9.1, AD-28)
    target_sources(albor-tests PRIVATE "./conditional/text_platform_font.test.macos.mm")

    # the file dialog suite asserts the panel configuration without showing it, which is the apple half of §5.3 (AD-16)
    target_sources(albor-tests PRIVATE "./conditional/file_dialog.test.macos.mm")
    set_source_files_properties("./conditional/file_dialog.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(albor-tests PRIVATE "-framework UniformTypeIdentifiers")
endif()

# the popup suite drives the win32 window adapter directly, because the popup shape is a native win32 surface
# (§5.1, AD-16). the adapter is linked plain rather than through its -auto interface, because only the whole-archive
# form pulls both platform_install units and collides on albor_platform_marker; the plain link pulls the window
# unit on demand and installs nothing, which the suite does not need because it calls the create factory directly
if(WIN32)
    target_sources(albor-tests PRIVATE "./conditional/platform_window_popup.test.win32.c++")
    target_link_libraries(albor-tests PRIVATE albor-platform-windows)
    # the clipboard suite drives the native win32 clipboard behind the installed factory, because the contract is
    # only proven against the real surface (§3.5, BDG-10). the adapter is already linked by the popup suite above,
    # and the suite installs the clipboard factory itself, so no whole archive marker collides
    target_sources(albor-tests PRIVATE "./conditional/clipboard.test.win32.c++")
    # the shared contract suite proves the same observable contract against the native surface, which the platform
    # suite's mechanics alone do not assert (§3.5, BDG-10). it installs the clipboard factory itself, so no whole
    # archive marker collides with the plain platform link the suites above use
    target_sources(albor-tests PRIVATE "./conditional/clipboard_contract.test.cpp")
    # the dialog suite asserts the native style a fixed frame omits, which the win32 half of §5.1 needs (§5.1, AD-16)
    target_sources(albor-tests PRIVATE "./conditional/platform_window_dialog.test.win32.c++")
    # the icon suite drives the per window WM_SETICON images and the process identity, which a double cannot prove (§5.1, §5.3)
    target_sources(albor-tests PRIVATE "./conditional/platform_window_icon.test.win32.c++")
    # the input suite drives the win32 window adapter's pointer path, because the move and the leave message are
    # native surfaces a double cannot prove; it mirrors the appkit suite one for one (§8.3, AD-16)
    target_sources(albor-tests PRIVATE "./conditional/platform_window_input.test.win32.c++")
    # the accessibility suite walks the ui automation hierarchy the win32 bridge publishes into, because the
    # role mapping is only reachable once the bridge hands its tree to that hierarchy (§10.2, AD-16). the suite
    # drives the provider directly and through a ui automation client, and asserts the WM_GETOBJECT hook answers
    target_sources(albor-tests PRIVATE "./conditional/accessibility_role.test.win32.c++")
    target_link_libraries(albor-tests PRIVATE uiautomationcore oleaut32)
    # the platform services suite drives the input method, dpi and the frame pacing thread directly (§5.3, §8.3)
    target_sources(albor-tests PRIVATE "./conditional/platform_services.test.win32.c++")
    # the platform font suite drives the vendored engine's directwrite halves, which are native win32 surfaces (§9.1, AD-28)
    target_sources(albor-tests PRIVATE "./conditional/text_platform_font.test.win32.c++")
    # the backend suite drives the direct3d device directly, which is the one module the portable suites never reach
    # (AD-16). the binary already names the backend, so the suite adds no second link of it (§3.2)
    target_sources(albor-tests PRIVATE "./conditional/render_albor_d3d.test.win32.c++")
    # the file dialog suite asserts the shell configuration without showing it, which is the win32 half of §5.3 (AD-16)
    target_sources(albor-tests PRIVATE "./conditional/file_dialog.test.win32.c++")
    target_link_libraries(albor-tests PRIVATE ole32 shell32)
endif()

# the linux font suite drives the fontconfig resolver and the sfnt it hands over, which is the linux half (§9.1, AD-28)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(albor-tests PRIVATE "./conditional/text_platform_font.test.linux.c++")
    # the vulkan backend suite drives the device and the read back directly, which is the linux gpu half (§6.3, AD-16)
    if(ALBOR_VULKAN_FOUND)
        target_sources(albor-tests PRIVATE "./conditional/render_albor_vulkan.test.linux.c++")
    endif()
    # the suite applies a private fontconfig configuration, so it links the same library the resolver did (§9.1)
    if(ALBOR_FONTCONFIG_FOUND)
        find_package(Fontconfig REQUIRED)
        target_compile_definitions(albor-tests PRIVATE ALBOR_HAVE_FONTCONFIG=1)
        target_link_libraries(albor-tests PRIVATE Fontconfig::Fontconfig)
    endif()
    # the accessibility suite speaks at-spi to the bridge on a private bus, which only a build with the bridge carries (§10.2)
    if(ALBOR_ATSPI_FOUND)
        target_sources(albor-tests PRIVATE "./conditional/accessibility_role.test.linux.c++")
        target_link_libraries(albor-tests PRIVATE PkgConfig::ATSPI_DBUS_PC)
    endif()
endif()


# the automation suite reaches the automation core, which exists only when it is enabled, so the suite is gathered
# under the same condition. a release configure has no such target, and referencing it would fail the link (AD-10)
if(ALBOR_AUTOMATION)
    target_sources(albor-tests PRIVATE "./conditional/automation.test.cpp" "./conditional/mcp_server.test.cpp")
    target_sources(albor-tests PRIVATE "./conditional/semantic_commands.test.cpp")
    target_sources(albor-tests PRIVATE "./conditional/command_commands.test.cpp")
    target_sources(albor-tests PRIVATE "./conditional/capture_commands.test.cpp" "./conditional/png_writer.test.cpp")
    # the deferred reply and the png worker are the two units the async capture path is built on (§6.1, §10.3)
    target_sources(albor-tests PRIVATE "./conditional/deferred_reply.test.cpp" "./conditional/capture_worker.test.cpp")
    # the typing command is a host unit the stage suite exercises directly, so it compiles into the runner (§10.3)
    target_sources(albor-tests PRIVATE "./conditional/input_commands.test.cpp" "${ALBOR_SOURCE_DIR}/albor/automation/host/input_commands.cpp")
    # the reference compatibility test drives the sample form, which exercises the widget set and layout paths (§16)
    target_sources(albor-tests PRIVATE "./conditional/reference_app.test.cpp")
    # the sample record is generated first, because the form facade includes its header (§11.2, AD-17)
    albor_build_native_record(albor-tests "${ALBOR_SOURCE_DIR}/examples/form/todo.manifest")
    # the generated directory is on the include path the test and the facade share (§11.3)
    target_include_directories(albor-tests PRIVATE "${CMAKE_BINARY_DIR}/generated/albor-tests")
    # the form facade is generated from the same source the form example ships, so the two cannot drift (§16)
    albor_build_ui_component(albor-tests "${ALBOR_SOURCE_DIR}/examples/form/widget_form.ui" --manifest "${ALBOR_SOURCE_DIR}/examples/form/todo.manifest")
    # the out of process suite drives a real host from a headless app, so no window server is needed (§13.2, §10.3)
    add_executable(albor-automation-reference-app "./automation/albor_automation_reference_app.cpp")
    target_include_directories(albor-automation-reference-app PRIVATE ${ALBOR_SOURCE_DIR} "${CMAKE_BINARY_DIR}/generated/albor-automation-reference-app")
    target_compile_features(albor-automation-reference-app PRIVATE cxx_std_20)
    albor_build_native_record(albor-automation-reference-app "${ALBOR_SOURCE_DIR}/examples/form/todo.manifest")
    albor_build_ui_component(albor-automation-reference-app "${ALBOR_SOURCE_DIR}/examples/form/widget_form.ui" --manifest "${ALBOR_SOURCE_DIR}/examples/form/todo.manifest")
    target_link_libraries(albor-automation-reference-app PRIVATE albor-render-software albor-platform-headless albor-text-harfbuzz albor-preview albor-automation-auto)
    # the python harness is a dev tool, so a host without an interpreter still builds the framework (§12)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_custom_target(albor-automation-compatibility COMMAND ${Python3_EXECUTABLE} "${ALBOR_SOURCE_DIR}/tools/automation-harness/run.py" --app $<TARGET_FILE:albor-automation-reference-app> WORKING_DIRECTORY "${ALBOR_SOURCE_DIR}" COMMENT "running the python automation compatibility suites" VERBATIM)
    endif()
    if(APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # the posix suites drive the unix socket transport the macos and linux hosts embed (§10.3, AD-10)
        target_sources(albor-tests PRIVATE "./conditional/automation_transport.test.cpp")
    endif()
    if(WIN32)
        # the windows suites drive the named pipe transport and the embedded host end to end (§10.3, AD-10)
        target_sources(albor-tests PRIVATE "./conditional/automation_transport.test.win32.c++")
        target_sources(albor-tests PRIVATE "./conditional/automation_host.test.win32.c++")
        target_link_libraries(albor-tests PRIVATE albor-automation-host)
    endif()
    target_link_libraries(albor-tests PRIVATE albor-automation)
endif()

# the allocation probe replaces the compiler's operator new, which an optimised build resolves before the archive
# member is ever pulled in, so a counting bound cannot hold there. the suite that asserts one is therefore held
# out of the release configuration at link time rather than left failing, which is what issue 31 asks for and
# what AD-04 requires of a configuration specific suite (§2.3, issue 31)
if(NOT ALBOR_CONFIGURATION STREQUAL "Release")
    target_sources(albor-tests PRIVATE "./conditional/allocation_release_blind.test.cpp")
endif()

# the test binary is executed directly rather than through ctest, so a suite that needs no display runs without one;
# the appkit window and file-dialog suites do need a window server session, which the macos ci job provides (§2.2)
include(GoogleTest)
# a test that presents into a window is bounded, so a compositor that stops draining fails the run instead of hanging it (§6.3)
gtest_discover_tests(albor-tests DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT 900)

# the generated font checks link a unit the embedding tool produced, which proves registration before main (§11.3, AD-34)
#
# the main test binary cannot carry the unit, because its suites clear the registry and one static registration
# would then answer a later test from a face that suite removed. this second binary owns the generated unit and
# asserts the load time installer and the weighted engine selection against real bytes (§2.2, §9.1)
add_executable(albor-generated-font-checks "./conditional/generated_fonts.test.cpp")
target_include_directories(albor-generated-font-checks PRIVATE ${ALBOR_SOURCE_DIR})
target_compile_features(albor-generated-font-checks PRIVATE cxx_std_20)
albor_build_font_assets(albor-generated-font-checks
    DEFAULT Lato
    FONTS
        Lato regular "${CMAKE_CURRENT_SOURCE_DIR}/fonts/Lato-Regular.ttf"
        Lato bold "${CMAKE_CURRENT_SOURCE_DIR}/fonts/Lato-Bold.ttf")
# the panel declares the generated family at its bold weight, which the compiler checks against the same asset list (§11.1, AD-34)
albor_build_ui_component(albor-generated-font-checks "${CMAKE_CURRENT_SOURCE_DIR}/vectors/font_panel.ui")
target_link_libraries(albor-generated-font-checks PRIVATE GTest::gtest_main albor-text-harfbuzz albor-widgets albor-layout)
# the win32 text resolver calls the platform text encoding, which the platform adapter publishes (§5.3, AD-16)
if(WIN32)
    target_link_libraries(albor-generated-font-checks PRIVATE albor-platform-windows)
endif()
gtest_discover_tests(albor-generated-font-checks DISCOVERY_TIMEOUT 60)

# the generated icon checks link a unit the embedding tool produced, which proves the helper and the registration end to end (§5.1, §6.4)
#
# the main test binary cannot carry the unit, because its suites clear the image registry and one generated set would then
# answer a later test from bytes that suite removed. this second binary owns the generated unit and asserts the declared
# identity and the decoded sizes against real png bytes
add_executable(albor-generated-icon-checks "./conditional/generated_icons.test.cpp")
target_include_directories(albor-generated-icon-checks PRIVATE ${ALBOR_SOURCE_DIR})
target_compile_features(albor-generated-icon-checks PRIVATE cxx_std_20)
albor_build_icon_assets(albor-generated-icon-checks
    APP_ID org.albor.tests.icons
    ICONS
        16 "${CMAKE_CURRENT_SOURCE_DIR}/icons/app-16.png"
        32 "${CMAKE_CURRENT_SOURCE_DIR}/icons/app-32.png")
target_link_libraries(albor-generated-icon-checks PRIVATE GTest::gtest_main albor-resources)
gtest_discover_tests(albor-generated-icon-checks DISCOVERY_TIMEOUT 60)

# the blend2d load time install checks need the whole archive link, which the main test binary cannot take (§6.3, AD-26)
#
# the main binary links albor-render-blend2d lazily, so the load time installers stay out of it and the suites
# above control the factory hooks themselves. this second binary links the archive whole, which runs both
# installers at load, and asserts that a plain link of the backend leaves a process that renders (§5.3)
add_executable(albor-render-blend2d-auto-checks "./conditional/blend2d_auto.test.cpp")
target_include_directories(albor-render-blend2d-auto-checks PRIVATE ${ALBOR_SOURCE_DIR})
target_compile_features(albor-render-blend2d-auto-checks PRIVATE cxx_std_20)
target_link_libraries(albor-render-blend2d-auto-checks PRIVATE GTest::gtest_main albor-render-blend2d-auto)
gtest_discover_tests(albor-render-blend2d-auto-checks DISCOVERY_TIMEOUT 60)

# the apple window half of the install only exists where the macos presenter does, so its suite joins under apple (§5.3, AD-16)
#
# the suite builds a real foreign object for the handle, which the presenter refuses by kind, and then presents a
# real stream of frames through a layer, so it is an objective c++ source and carries arc like the other
# conditional platform suites. the stream is what measures the footprint, which only quartzcore and metal allocate
# into, so both frameworks are named here rather than through the backend's private link (§5.3, §6.3, AD-16)
if(APPLE)
    target_sources(albor-render-blend2d-auto-checks PRIVATE "./conditional/blend2d_window_auto.test.macos.mm")
    set_source_files_properties("./conditional/blend2d_window_auto.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    target_link_libraries(albor-render-blend2d-auto-checks PRIVATE "-framework AppKit" "-framework Foundation" "-framework Metal" "-framework QuartzCore")
    # the hide and show suite drives the appkit window adapter, which the blend2d archive does not carry (§5.3, AD-16)
    target_link_libraries(albor-render-blend2d-auto-checks PRIVATE albor-platform-macos)
endif()

# the win32 window half builds a swapchain on a hidden window, which the suite drives through the real factory (§5.3, AD-16)
if(WIN32)
    target_sources(albor-render-blend2d-auto-checks PRIVATE "./conditional/blend2d_window_auto.test.win32.c++")
    # the hide and show suite drives the win32 window adapter, which the blend2d archive does not carry (§5.3, AD-16)
    target_link_libraries(albor-render-blend2d-auto-checks PRIVATE albor-platform-windows)
endif()

# the albor load time install checks need the whole archive link, which the main test binary cannot take (§6.3, AD-26)
#
# the main binary links albor-render-albor lazily, so the load time installer stays out of it and the suites above
# control the factory hook themselves. this second binary links the archive whole, which runs the installer at
# load, and asserts the marker the in-repo backend carries (§6.3). a backend exists on apple and windows, so the
# check joins under both (AD-16)
if(APPLE OR WIN32)
    add_executable(albor-render-albor-auto-checks "./conditional/albor_auto.test.cpp")
    target_include_directories(albor-render-albor-auto-checks PRIVATE ${ALBOR_SOURCE_DIR})
    target_compile_features(albor-render-albor-auto-checks PRIVATE cxx_std_20)
    target_link_libraries(albor-render-albor-auto-checks PRIVATE GTest::gtest_main albor-render-albor-auto)
    gtest_discover_tests(albor-render-albor-auto-checks DISCOVERY_TIMEOUT 60)
endif()

if(APPLE)
    # the backend suite drives the metal device directly, which is the one module the portable suites never reach
    target_sources(albor-tests PRIVATE "./conditional/render_albor_metal.test.macos.mm")
    set_source_files_properties("./conditional/render_albor_metal.test.macos.mm" PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
    # the frameworks are what this suite's own sources reach, so naming the backend again would link it twice (§3.2)
    target_link_libraries(albor-tests PRIVATE "-framework Foundation" "-framework Metal" "-framework QuartzCore")
endif()

# the automation host integration test verifies the transparent host lifecycle (§10.3, AD-10, AD-20)
if(ALBOR_AUTOMATION AND (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    # both posix hosts embed the same unix socket endpoint, so the lifecycle suite is one shared source (§10.3, AD-10)
    add_executable(albor-automation-host-tests "./conditional/automation_host.test.cpp")
    target_include_directories(albor-automation-host-tests PRIVATE ${ALBOR_SOURCE_DIR})
    target_compile_features(albor-automation-host-tests PRIVATE cxx_std_20)
    target_link_libraries(albor-automation-host-tests PRIVATE GTest::gtest_main albor-automation-auto albor-render-software)
    gtest_discover_tests(albor-automation-host-tests DISCOVERY_TIMEOUT 60)
endif()

# the build-scope fixture is its own product, which the §14.3 check compiles and observes (AGENTS.md, §14.3)
add_subdirectory(scope)

# the collection fixture generates its facade, which the test binary links so the generated code is compiled (§8.1)
# the row model it repeats over arrives through albor-widgets, which albor-preview publishes (§18.3, AD-13)
add_subdirectory(vectors)
target_link_libraries(albor-tests PRIVATE albor-vector-fixture)

# the include folder consumer compiles beside a decoy consumer core root, which locks the albor/ resolution (#152, §3.5)
add_subdirectory(include-folder-consumer)

# the linux platform suite is a separate binary, because the linux adapters carry their own platform marker (§5.3, AD-16)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (ALBOR_WAYLAND_FOUND OR ALBOR_X11_FOUND))
    # the sources and adapters each configured linux half contributes to the one suite
    set(ALBOR_LINUX_TEST_SOURCES)
    set(ALBOR_LINUX_TEST_LINKS)
    set(ALBOR_LINUX_TEST_DEFINITIONS)
    # the shared clipboard contract suite is one source, which runs against whichever adapter the session installs (§3.5, BDG-10)
    list(APPEND ALBOR_LINUX_TEST_SOURCES "./conditional/clipboard_contract.test.cpp")
    # the wayland suites drive the xdg adapter and its portals, which exist only where wayland was configured
    if(ALBOR_WAYLAND_FOUND)
        list(APPEND ALBOR_LINUX_TEST_SOURCES "./conditional/wayland_platform.test.linux.c++" "./conditional/wayland_clipboard.test.linux.c++" "./conditional/portal.test.linux.c++")
        list(APPEND ALBOR_LINUX_TEST_LINKS albor-platform-wayland-auto albor-widgets)
    endif()
    # the x11 suite drives the tier two adapter, which exists only where xcb and xkbcommon were configured
    if(ALBOR_X11_FOUND)
        list(APPEND ALBOR_LINUX_TEST_SOURCES "./conditional/x11_platform.test.linux.c++")
        list(APPEND ALBOR_LINUX_TEST_LINKS albor-platform-x11-auto)
        # the suites that reach the x11 adapter see the xcb half only where it was configured (§5.3)
        list(APPEND ALBOR_LINUX_TEST_DEFINITIONS ALBOR_HAVE_X11=1)
    endif()
    # the gpu window suite presents through the same native handle, which joins only where vulkan was built (§6.3, AD-16)
    if(ALBOR_VULKAN_FOUND)
        list(APPEND ALBOR_LINUX_TEST_SOURCES "./conditional/render_albor_vulkan_window.test.linux.c++")
        # the suite drives the backend directly, so the plain archive avoids a second whole archive marker (§6.3)
        list(APPEND ALBOR_LINUX_TEST_LINKS albor-render-albor)
    endif()
    # the cpu canvas presents through the same wayland surface, and joins only where blend2d was built (§6.3, AD-26)
    if(ALBOR_WAYLAND_FOUND AND TARGET albor-render-blend2d-auto)
        list(APPEND ALBOR_LINUX_TEST_SOURCES "./conditional/blend2d_window_auto.test.linux.c++")
        list(APPEND ALBOR_LINUX_TEST_LINKS albor-render-blend2d-auto)
    endif()
    add_executable(albor-linux-tests ${ALBOR_LINUX_TEST_SOURCES})
    target_include_directories(albor-linux-tests PRIVATE ${ALBOR_SOURCE_DIR})
    target_compile_features(albor-linux-tests PRIVATE cxx_std_20)
    target_compile_definitions(albor-linux-tests PRIVATE ${ALBOR_LINUX_TEST_DEFINITIONS})
    target_link_libraries(albor-linux-tests PRIVATE ${ALBOR_LINUX_TEST_LINKS} GTest::gtest_main)
endif()

# the FetchContent fixture is a standalone consumer, so the framework drives it as an explicit target (§4, §13.2)
set(ALBOR_FETCH_REPOSITORY "https://github.com/AlborCore/albor.git" CACHE STRING "the repository the FetchContent smoke fixture clones")
set(ALBOR_FETCH_TAG "" CACHE STRING "the pushed commit the FetchContent smoke fixture clones, empty means HEAD")
if(NOT ALBOR_FETCH_TAG)
    execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" OUTPUT_VARIABLE ALBOR_FETCH_TAG OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
endif()
add_custom_target(albor-fetch-consumer-smoke
    COMMAND ${CMAKE_COMMAND} -S "${CMAKE_CURRENT_SOURCE_DIR}/fetch-consumer" -B "${CMAKE_BINARY_DIR}/fetch-consumer-smoke" -G "${CMAKE_GENERATOR}" "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}" "-DVCPKG_OVERLAY_TRIPLETS=${ALBOR_SOURCE_DIR}/.triplets" "-DCMAKE_BUILD_TYPE=Release" "-DALBOR_FETCH_REPOSITORY=${ALBOR_FETCH_REPOSITORY}" "-DALBOR_FETCH_TAG=${ALBOR_FETCH_TAG}"
    COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}/fetch-consumer-smoke"
    COMMENT "building the standalone FetchContent consumer fixture"
    VERBATIM)
