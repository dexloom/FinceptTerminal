# Sample Fincept Terminal plugin. Needs only Qt and the plugin API headers:
#   cmake -S . -B <build> -DCMAKE_PREFIX_PATH=<Qt> [-DFINCEPT_PLUGIN_API_DIR=<dir>]
#   cmake --build <build>
# The terminal's tests build this same file as a subdirectory.
cmake_minimum_required(VERSION 3.20)
project(fincept_hello_plugin LANGUAGES CXX)

set(FINCEPT_PLUGIN_API_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../../src/plugin_api"
    CACHE PATH "Folder with PluginApi.h and HostServices.h")

if(NOT TARGET Qt6::Widgets)
    # Qt 6.8 asks for the AGL framework, which current macOS SDKs no longer have.
    if(APPLE AND NOT TARGET WrapOpenGL::WrapOpenGL)
        find_package(OpenGL REQUIRED)
        add_library(WrapOpenGL::WrapOpenGL INTERFACE IMPORTED)
        target_link_libraries(WrapOpenGL::WrapOpenGL INTERFACE "-framework OpenGL")
        set(WrapOpenGL_FOUND ON)
    endif()
    find_package(Qt6 REQUIRED COMPONENTS Core Widgets)
endif()

add_library(fincept_hello MODULE HelloPlugin.cpp)
target_include_directories(fincept_hello PRIVATE "${FINCEPT_PLUGIN_API_DIR}")
target_link_libraries(fincept_hello PRIVATE Qt6::Core Qt6::Widgets)
set_target_properties(fincept_hello PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    AUTOMOC ON
    UNITY_BUILD OFF
    # Export only the plugin entry point. The terminal and a plugin may both have
    # a class of the same name, and the loader merges visible inline symbols.
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    SUFFIX "${CMAKE_SHARED_LIBRARY_SUFFIX}"
    # No path to the build machine's Qt inside the library: it uses the Qt the
    # terminal has already loaded.
    SKIP_BUILD_RPATH ON)
