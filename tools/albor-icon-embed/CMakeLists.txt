# the icon embedding driver, which turns declared icon sizes into generated registration units (§5.1, §6.4)

# gather cpp sources (all platforms)
file(GLOB_RECURSE CPP_SOURCES "./*.cpp")

# create the driver executable from the gathered cpp sources
add_executable(albor-icon-embed ${CPP_SOURCES})

# the driver includes through the project root, which is where the module includes point (§3.5)
target_include_directories(albor-icon-embed PRIVATE ${ALBOR_SOURCE_DIR})
target_compile_features(albor-icon-embed PRIVATE cxx_std_20)

# the driver is a compile time tool, so it links the manifest library for its diagnostics and writer (§5.1, §14.2)
target_link_libraries(albor-icon-embed PRIVATE albor-manifest)
