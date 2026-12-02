cmake_minimum_required(VERSION 3.20)
project(TouchpadInk VERSION 4.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_executable(TouchpadInk WIN32
    src/main.cpp
    src/common.cpp
    src/paths.cpp
    src/log.cpp
    src/session.cpp
    src/pad.cpp
    src/input.cpp
    src/uia.cpp
    src/ink_engine.cpp
    src/gfx.cpp
    src/overlay.cpp
    src/typing_view.cpp
    src/draw_view.cpp
    src/ppt_view.cpp
    src/hud.cpp
    src/tray.cpp
    src/autostart.cpp
    src/host.cpp
)

target_include_directories(TouchpadInk PRIVATE src)
target_compile_definitions(TouchpadInk PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00 WINVER=0x0A00
)
target_compile_options(TouchpadInk PRIVATE /utf-8 /W4 /EHsc /permissive- /Zc:__cplusplus)
target_link_libraries(TouchpadInk PRIVATE
    user32 gdi32 gdiplus shell32 shlwapi ole32 oleaut32
    uiautomationcore imm32 hid setupapi winmm windowsapp runtimeobject
)

set_property(DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR} PROPERTY VS_STARTUP_PROJECT TouchpadInk)
