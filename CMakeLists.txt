cmake_minimum_required(VERSION 3.14)
project(AverageSynthSoftware VERSION 0.5.0 LANGUAGES CXX C)

# Without a build type CMake compiles with no optimisation at all, which makes ImGui and the synth several times
# slower. Default to Release unless -DCMAKE_BUILD_TYPE=... was given.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(FETCHCONTENT_QUIET OFF CACHE BOOL "" FORCE)

include(FetchContent)

# miniaudio (audio output)
FetchContent_Declare(
    miniaudio
    GIT_REPOSITORY  https://github.com/mackron/miniaudio.git
    GIT_TAG         master
    GIT_SHALLOW     TRUE
    USES_TERMINAL_DOWNLOAD  TRUE
)

# TinySoundFont (SoundFont synthesis, single header tsf.h)
FetchContent_Declare(
    tinysoundfont
    GIT_REPOSITORY  https://github.com/schellingb/TinySoundFont.git
    GIT_TAG         main
    GIT_SHALLOW     TRUE
    USES_TERMINAL_DOWNLOAD  TRUE
)

# Dear ImGui (GUI). It has no CMake build of its own, so we compile the files we need below.
FetchContent_Declare(
    imgui
    GIT_REPOSITORY  https://github.com/ocornut/imgui.git
    GIT_TAG         v1.91.9
    GIT_SHALLOW     TRUE
    USES_TERMINAL_DOWNLOAD  TRUE
)

FetchContent_MakeAvailable(miniaudio tinysoundfont imgui)

find_package(Threads REQUIRED)
find_package(SDL2 REQUIRED)   # sudo apt install libsdl2-dev

# ImGui core + SDL2 / SDL_Renderer backends
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl2.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlrenderer2.cpp
)
target_include_directories(imgui PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
if(TARGET SDL2::SDL2)
    target_link_libraries(imgui PUBLIC SDL2::SDL2)
else()
    target_include_directories(imgui PUBLIC ${SDL2_INCLUDE_DIRS})
    target_link_libraries(imgui PUBLIC ${SDL2_LIBRARIES})
endif()

add_executable(AverageSynthSoftwareGUI
    synth_gui.cpp
    audio.cpp
    soundfonts.cpp
    synth.cpp
    input.cpp
    help.cpp
    piano.cpp
    ui.cpp
    project.cpp
    midi_import.cpp
    prefs.cpp
    uifont.cpp
    export_audio.cpp
    instance.cpp
)

target_compile_definitions(AverageSynthSoftwareGUI PRIVATE APP_VERSION_STRING="${PROJECT_VERSION}")

target_include_directories(AverageSynthSoftwareGUI PRIVATE
    ${miniaudio_SOURCE_DIR}
    ${tinysoundfont_SOURCE_DIR}
)

target_link_libraries(AverageSynthSoftwareGUI PRIVATE
    imgui
    Threads::Threads
    ${CMAKE_DL_LIBS}
    m
)
