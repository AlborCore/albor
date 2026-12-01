# the application icon example, which embeds sizes at build time and applies the identity before the first window (§5.1, §5.3)

# the example uses the public umbrella, which exists only where a desktop platform and a renderer were configured (AD-16)
if(NOT TARGET albor)
    message(STATUS "albor-app-icon: skipped, the example needs a desktop platform and a renderer")
    return()
endif()

# gather cpp sources (all platforms)
file(GLOB_RECURSE CPP_SOURCES "./*.cpp")

# create the executable from the gathered cpp sources
add_executable(albor-app-icon ${CPP_SOURCES})

# the generated icon unit carries the identity and the three sizes into the binary (§5.1, §6.4)
albor_build_icon_assets(albor-app-icon
    APP_ID org.albor.examples.appicon
    ICONS
        16 app-16.png
        32 app-32.png
        48 app-48.png
)

# the public target carries the platform, text engine and recommended renderer (§3.3, AD-19)
target_include_directories(albor-app-icon PRIVATE ${ALBOR_SOURCE_DIR})
target_compile_features(albor-app-icon PRIVATE cxx_std_20)
target_link_libraries(albor-app-icon PRIVATE albor)
