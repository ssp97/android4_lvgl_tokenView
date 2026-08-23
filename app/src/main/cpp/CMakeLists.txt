cmake_minimum_required(VERSION 3.22.1)
project(android_lvgl_demo C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# LVGL's CMake project consumes this path.
set(LV_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE STRING "" FORCE)
set(LV_CONF_INCLUDE_SIMPLE ON CACHE BOOL "" FORCE)
set(LV_LVGL_H_INCLUDE_SIMPLE ON CACHE BOOL "" FORCE)
add_subdirectory(lvgl)

add_library(lvgl_demo SHARED
    native_app.c
    token_view.c
    token_font_112.c
    "${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c"
)

target_include_directories(lvgl_demo PRIVATE
    "${ANDROID_NDK}/sources/android/native_app_glue"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

target_compile_options(lvgl_demo PRIVATE
    $<$<CONFIG:Debug>:-O2>
    -Wall
    -Wextra
    -Wpedantic
)

# Keep the installable debug APK observable, but do not render LVGL at -O0.
target_compile_options(lvgl PRIVATE $<$<CONFIG:Debug>:-O2>)

target_link_options(lvgl_demo PRIVATE
    "-Wl,-u,ANativeActivity_onCreate"
)

target_link_libraries(lvgl_demo PRIVATE
    lvgl::lvgl
    android
    log
)
