cmake_minimum_required(VERSION 3.21)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if ("${CMAKE_SYSTEM_NAME}" STREQUAL "iOS" OR IOS)
    set(CMAKE_OSX_ARCHITECTURES "arm64")
else()
    set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64")
endif()
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(AnimatedIcons VERSION 1.0.0)

add_library(${PROJECT_NAME} SHARED src/main.cpp src/Gif.cpp)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

include(FetchContent)
if (NOT GEODE_BINDINGS_REPO_PATH AND NOT DEFINED ENV{GEODE_BINDINGS_REPO_PATH})
    FetchContent_Declare(geode_bindings
        GIT_REPOSITORY https://github.com/geode-sdk/bindings.git
        GIT_TAG 7f6c2a75742856de88dad354e576dcff8a28e881
        SOURCE_SUBDIR bindings
    )
    FetchContent_MakeAvailable(geode_bindings)
    set(GEODE_BINDINGS_REPO_PATH "${geode_bindings_SOURCE_DIR}")
endif()
option(SKIP_BUILDING_CODEGEN "Use the prebuilt Geode Codegen" OFF)
add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)

FetchContent_Declare(giflib
    GIT_REPOSITORY https://github.com/aseprite/giflib.git
    GIT_TAG a8e3114a81f0987a61d06a41c99fd7cc2d58232c
)
FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG 6b5799bae8a1fe3792691ef4b72ae26434c3e799
)
FetchContent_MakeAvailable(giflib stb)

add_library(animated_icons_giflib STATIC
    ${giflib_SOURCE_DIR}/dgif_lib.c
    ${giflib_SOURCE_DIR}/gifalloc.c
    ${giflib_SOURCE_DIR}/openbsd-reallocarray.c
)
set_target_properties(animated_icons_giflib PROPERTIES
    C_STANDARD 99
    C_VISIBILITY_PRESET hidden
    POSITION_INDEPENDENT_CODE ON
)
target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE ${giflib_SOURCE_DIR} ${stb_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} animated_icons_giflib)

if (CMAKE_SYSTEM_NAME STREQUAL "iOS" OR IOS)
    target_link_libraries(${PROJECT_NAME} "-framework OpenGLES")
elseif (APPLE)
    target_link_libraries(${PROJECT_NAME} "-framework OpenGL")
elseif (ANDROID)
    target_link_libraries(${PROJECT_NAME} GLESv2)
elseif (WIN32)
    target_link_libraries(${PROJECT_NAME} opengl32)
endif()

setup_geode_mod(${PROJECT_NAME})
