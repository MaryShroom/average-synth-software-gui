cmake_minimum_required(VERSION 3.14)
project(AverageSynthSoftware VERSION 0.10.0 LANGUAGES CXX C)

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

# TinySoundFont is not downloaded any more: src/audio/tsf.h is our own patched copy of it (MIT, the licence text is in the file); waste.cpp builds it.

# stb_vorbis (Ogg Vorbis decoder, public domain / MIT): TinySoundFont uses it to read compressed SoundFont 3 (.sf3) files
FetchContent_Declare(
    stb
    GIT_REPOSITORY  https://github.com/nothings/stb.git
    GIT_TAG         master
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

# nanosvg (draws the SVG icons in icons/ at the size the interface needs). Header only, it has a CMake file we do not want.
FetchContent_Declare(
    nanosvg
    GIT_REPOSITORY  https://github.com/memononen/nanosvg.git
    GIT_TAG         master
    GIT_SHALLOW     TRUE
    SOURCE_SUBDIR   src
    USES_TERMINAL_DOWNLOAD  TRUE
)

# CLAP headers (MIT, headers only: no library is linked). They let the program host CLAP effects as an aux effect type.
FetchContent_Declare(
    clap
    GIT_REPOSITORY  https://github.com/free-audio/clap.git
    GIT_TAG         1.2.9
    GIT_SHALLOW     TRUE
    SOURCE_SUBDIR   include
    USES_TERMINAL_DOWNLOAD  TRUE
)

FetchContent_MakeAvailable(miniaudio imgui nanosvg stb clap)

# RtMidi (MIDI keyboard input through ALSA). Optional: it needs the ALSA development files (sudo apt install libasound2-dev);
# without them the program still builds, just without MIDI input (Settings says so).
# Fedora: alsa-lib-devel, Arch: alsa-lib (its package includes the headers).
find_package(ALSA QUIET)
if(ALSA_FOUND)
    FetchContent_Declare(
        rtmidi
        GIT_REPOSITORY  https://github.com/thestk/rtmidi.git
        GIT_TAG         6.0.0
        GIT_SHALLOW     TRUE
        USES_TERMINAL_DOWNLOAD  TRUE
    )
    set(RTMIDI_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(RTMIDI_BUILD_STATIC_LIBS ON  CACHE BOOL "" FORCE)
    set(RTMIDI_BUILD_TESTING     OFF CACHE BOOL "" FORCE)
    set(RTMIDI_API_JACK          OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(rtmidi)
else()
    message(WARNING "ALSA development files not found: building without MIDI keyboard input (Debian / Ubuntu: libasound2-dev, Fedora: alsa-lib-devel, Arch: alsa-lib)")
endif()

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

# stb_vorbis.c is a C file (its implementation is built here, audio.cpp only includes its declarations)
add_library(stbvorbis STATIC ${stb_SOURCE_DIR}/stb_vorbis.c)
target_compile_options(stbvorbis PRIVATE -w)
target_include_directories(stbvorbis PUBLIC ${stb_SOURCE_DIR})

# The icons: every icons/*.svg is written into icons_data.cpp (a string per file) so the program needs no files next to it.
# Add or change an svg and run cmake again (or just build: the folder is watched).
file(GLOB ICON_SVGS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/icons/*.svg)
set(ICON_DATA_CPP ${CMAKE_CURRENT_BINARY_DIR}/icons_data.cpp)
# CONFIGURE_DEPENDS only notices files that are added or removed. Edited files must re-run the generation too, or icons_data.cpp keeps the old drawings.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${ICON_SVGS})
set(ICON_DATA_TEXT "#include \"icons.h\"\nconst IconSource ICON_SOURCES[] = {\n")
foreach(svg ${ICON_SVGS})
    get_filename_component(icon_name ${svg} NAME_WE)
    file(READ ${svg} icon_text)
    string(APPEND ICON_DATA_TEXT "{ \"${icon_name}\", R\"ICONSVG(${icon_text})ICONSVG\" },\n")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${svg})
endforeach()
string(APPEND ICON_DATA_TEXT "{ nullptr, nullptr } };\n")
file(WRITE ${ICON_DATA_CPP}.tmp "${ICON_DATA_TEXT}")
execute_process(COMMAND ${CMAKE_COMMAND} -E copy_if_different ${ICON_DATA_CPP}.tmp ${ICON_DATA_CPP})

add_executable(AverageSynthSoftwareGUI
    src/app/synth_gui.cpp
    src/audio/audio.cpp
    src/audio/clap_host.cpp
    src/audio/waste.cpp
    src/audio/capture.cpp
    src/io/audiorec.cpp
    src/app/soundfonts.cpp
    src/audio/synth.cpp
    src/app/input.cpp
    src/ui/help.cpp
    src/ui/about.cpp
    src/ui/piano.cpp
    src/ui/theme.cpp
    src/ui/ui.cpp
    src/ui/ui_common.cpp
    src/ui/ui_channels.cpp
    src/ui/ui_roll.cpp
    src/ui/ui_control.cpp
    src/ui/ui_mixer.cpp
    src/ui/ui_takes.cpp
    src/ui/ui_rack.cpp
    src/ui/ui_project.cpp
    src/ui/ui_pads.cpp
    src/ui/ui_sampler.cpp
    src/ui/ui_effects.cpp
    src/ui/ui_settings.cpp
    src/ui/ui_visual.cpp
    src/io/project.cpp
    src/io/midi_import.cpp
    src/app/prefs.cpp
    src/app/cpu_awake.cpp
    src/ui/uifont.cpp
    src/io/export_audio.cpp
    src/app/instance.cpp
    src/io/midi_in.cpp
    src/ui/icons.cpp
    ${ICON_DATA_CPP}
)

target_compile_definitions(AverageSynthSoftwareGUI PRIVATE APP_VERSION_STRING="${PROJECT_VERSION}")

target_include_directories(AverageSynthSoftwareGUI PRIVATE
    ${miniaudio_SOURCE_DIR}
)
target_include_directories(AverageSynthSoftwareGUI SYSTEM PRIVATE ${nanosvg_SOURCE_DIR}/src ${clap_SOURCE_DIR}/include)
# The sources live in src/<module>/ and include each other by file name only, so the four folders go on the include path.
target_include_directories(AverageSynthSoftwareGUI PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/src/app
    ${CMAKE_CURRENT_SOURCE_DIR}/src/audio
    ${CMAKE_CURRENT_SOURCE_DIR}/src/io
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ui
)

# A small tool to try the audio input on its own (not built by default):  cmake --build build --target ASSCaptureTest
add_executable(ASSCaptureTest EXCLUDE_FROM_ALL tools/capture_test.cpp)
target_include_directories(ASSCaptureTest PRIVATE ${miniaudio_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/src/audio)
target_link_libraries(ASSCaptureTest PRIVATE Threads::Threads ${CMAKE_DL_LIBS} m)

if(ALSA_FOUND)
    target_compile_definitions(AverageSynthSoftwareGUI PRIVATE ASS_HAVE_MIDI=1)
    target_include_directories(AverageSynthSoftwareGUI PRIVATE ${rtmidi_SOURCE_DIR})
    target_link_libraries(AverageSynthSoftwareGUI PRIVATE rtmidi)
endif()

# X11 (libx11-dev): the window a plugin that only has an embedded window is drawn into (CLAP). Without it, only plugins with a floating window get a Window button.
find_package(X11 QUIET)
if(X11_FOUND AND X11_X11_LIB)
    target_compile_definitions(AverageSynthSoftwareGUI PRIVATE ASS_HAVE_X11=1)
    target_include_directories(AverageSynthSoftwareGUI PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(AverageSynthSoftwareGUI PRIVATE ${X11_X11_LIB})
endif()

target_link_libraries(AverageSynthSoftwareGUI PRIVATE
    imgui
    stbvorbis
    Threads::Threads
    ${CMAKE_DL_LIBS}
    m
)
