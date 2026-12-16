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

add_library(${PROJECT_NAME} SHARED
    src/main.cpp src/Gif.cpp src/Atlas.cpp src/Gdi.cpp
    src/EditorImport.cpp src/EditorAtlas.cpp
)

if (NOT DEFINED ENV{GEODE_SDK})
    message(FATAL_ERROR "Unable to find Geode SDK! Please define GEODE_SDK environment variable to point to Geode")
else()
    message(STATUS "Found Geode: $ENV{GEODE_SDK}")
endif()

include(FetchContent)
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
set(libwebp_revision a4d7a715337ded4451fec90ff8ce79728e04126c) # v1.5.0
if (CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    # Includes the universal macOS build fix and removes -mno-sse2.
    set(libwebp_revision 8ca4c43f883d576e810e3b069451ba25a447aff8)
endif()
FetchContent_Declare(libwebp
    GIT_REPOSITORY https://github.com/webmproject/libwebp.git
    GIT_TAG ${libwebp_revision}
)
FetchContent_Declare(pugixml
    GIT_REPOSITORY https://github.com/zeux/pugixml.git
    GIT_TAG db78afc2b7d8f043b4bc6b185635d949ea2ed2a8
)
FetchContent_Declare(miniz
    GIT_REPOSITORY https://github.com/richgel999/miniz.git
    GIT_TAG 293d4db1b7d0ffee9756d035b9ac6f7431ef8492
    SOURCE_SUBDIR no-cmake-project
)
FetchContent_MakeAvailable(giflib stb miniz)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/miniz_export.h" "#pragma once\n#define MINIZ_EXPORT\n")
add_library(animated_icons_miniz STATIC
    ${miniz_SOURCE_DIR}/miniz.c ${miniz_SOURCE_DIR}/miniz_tinfl.c
    ${miniz_SOURCE_DIR}/miniz_tdef.c ${miniz_SOURCE_DIR}/miniz_zip.c)
set_target_properties(animated_icons_miniz PROPERTIES POSITION_INDEPENDENT_CODE ON C_VISIBILITY_PRESET hidden)
target_include_directories(animated_icons_miniz PUBLIC ${miniz_SOURCE_DIR} ${CMAKE_CURRENT_BINARY_DIR})
target_compile_definitions(animated_icons_miniz PUBLIC MINIZ_NO_STDIO MINIZ_NO_ZLIB_COMPATIBLE_NAMES MINIZ_NO_ARCHIVE_WRITING_APIS)
function(add_xml_dependency)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    FetchContent_MakeAvailable(pugixml)
endfunction()
add_xml_dependency()
# Geometry Dash already exports an older pugixml; isolate our parser's symbols.
target_compile_definitions(pugixml-static PRIVATE pugi=animated_icons_pugi)
set_source_files_properties(src/Atlas.cpp PROPERTIES COMPILE_DEFINITIONS pugi=animated_icons_pugi SKIP_PRECOMPILE_HEADERS ON)

function(add_webp_dependency)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    foreach(option ANIM_UTILS CWEBP DWEBP GIF2WEBP IMG2WEBP VWEBP WEBPINFO WEBPMUX EXTRAS)
        set(WEBP_BUILD_${option} OFF CACHE BOOL "Disable unused libwebp components" FORCE)
    endforeach()
    set(WEBP_BUILD_LIBWEBPMUX ON CACHE BOOL "Build WebP animation encoder" FORCE)
    FetchContent_MakeAvailable(libwebp)
endfunction()
add_webp_dependency()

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
if (WIN32)
    target_compile_definitions(animated_icons_giflib PRIVATE open=_open close=_close fdopen=_fdopen)
endif()
target_include_directories(${PROJECT_NAME} SYSTEM PRIVATE ${giflib_SOURCE_DIR} ${stb_SOURCE_DIR})
target_link_libraries(${PROJECT_NAME} animated_icons_giflib animated_icons_miniz webpdemux libwebpmux pugixml)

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
