cmake_minimum_required(VERSION 3.25)
if(POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<IF:$<AND:$<C_COMPILER_ID:MSVC>,$<CXX_COMPILER_ID:MSVC>>,$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>,>" CACHE STRING "")
endif()
project(RetroCap LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

find_package(Threads REQUIRED)

function(retrocap_set_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /EHsc /utf-8 /fp:precise)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -fno-fast-math)
    endif()
endfunction()

add_library(RetroCapDsp STATIC
    src/dsp/MusicalTime.h
    src/dsp/HostClock.h
    src/dsp/RepeatLadder.h
    src/dsp/SpscQueue.h
    src/dsp/AudioRingBuffer.h
    src/dsp/AudioRingBuffer.cpp
    src/dsp/MidiRingBuffer.h
    src/dsp/MidiRingBuffer.cpp
    src/dsp/PreviewEngine.h
    src/dsp/PreviewEngine.cpp
    src/dsp/LogScope.h
    src/dsp/LogScope.cpp
    src/ui/LogAxis.h
    src/ui/UiLayout.h
)

target_include_directories(RetroCapDsp
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
retrocap_set_warnings(RetroCapDsp)

add_library(RetroCapIo STATIC
    src/io/JsonMini.h
    src/io/WavWriter.h
    src/io/WavWriter.cpp
    src/io/MidiFileWriter.h
    src/io/MidiFileWriter.cpp
    src/io/CaptureExporter.h
    src/io/CaptureExporter.cpp
    src/ui/OsFileDrag.h
    src/bridge/BitwigBridgeClient.h
    src/bridge/BitwigBridgeClient.cpp
)

target_link_libraries(RetroCapIo
    PUBLIC
        RetroCapDsp
        Threads::Threads
)
if(WIN32)
    target_link_libraries(RetroCapIo PUBLIC ws2_32)
endif()
retrocap_set_warnings(RetroCapIo)

add_executable(RetroCapTests
    tests/TestMain.cpp
    tests/TestClockAndLadder.cpp
    tests/TestAudioAndMidiPreview.cpp
    tests/TestLogAxisAndScope.cpp
    tests/TestExportersAndBridge.cpp
)

target_link_libraries(RetroCapTests PRIVATE RetroCapIo)
retrocap_set_warnings(RetroCapTests)

enable_testing()
add_test(NAME RetroCapTests COMMAND RetroCapTests)

set(CLAP_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libs/clap/include")
if(EXISTS "${CLAP_INCLUDE_DIR}/clap/clap.h")
    set(RETROCAP_PLUGIN_SOURCES
        src/clap/ParamIds.h
        src/clap/RetroCapPlugin.h
        src/clap/RetroCapPlugin.cpp
        src/clap/ClapEntry.cpp
    )

    if(WIN32)
        list(APPEND RETROCAP_PLUGIN_SOURCES
            src/ui/OsFileDragWin32.cpp
            src/ui/D2DRenderer.h
            src/ui/D2DRenderer.cpp
            src/ui/Win32GuiHost.h
            src/ui/Win32GuiHost.cpp
        )
    elseif(UNIX AND NOT APPLE)
        find_package(X11 REQUIRED)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
        list(APPEND RETROCAP_PLUGIN_SOURCES
            src/ui/OsFileDragX11.cpp
            src/ui/CairoRenderer.h
            src/ui/CairoRenderer.cpp
            src/ui/X11GuiHost.h
            src/ui/X11GuiHost.cpp
        )
    else()
        message(FATAL_ERROR "Unsupported platform for RetroCap CLAP plugin build.")
    endif()

    add_library(RetroCap MODULE ${RETROCAP_PLUGIN_SOURCES})

    set_target_properties(RetroCap PROPERTIES
        PREFIX ""
        OUTPUT_NAME "RetroCap"
        SUFFIX ".clap"
    )

    if(NOT WIN32)
        set_target_properties(RetroCap PROPERTIES
            CXX_VISIBILITY_PRESET hidden
            VISIBILITY_INLINES_HIDDEN ON
        )
    endif()

    target_include_directories(RetroCap PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CLAP_INCLUDE_DIR}
    )

    target_link_libraries(RetroCap PRIVATE RetroCapIo)
    if(WIN32)
        target_link_libraries(RetroCap PRIVATE
            d2d1
            dwrite
            ole32
            user32
            gdi32
        )
    elseif(UNIX AND NOT APPLE)
        target_link_libraries(RetroCap PRIVATE
            ${X11_LIBRARIES}
            PkgConfig::CAIRO
        )
        target_include_directories(RetroCap PRIVATE ${X11_INCLUDE_DIR})
    endif()

    retrocap_set_warnings(RetroCap)

    add_custom_command(TARGET RetroCap POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_SOURCE_DIR}/dist"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:RetroCap>" "${CMAKE_CURRENT_SOURCE_DIR}/dist/RetroCap.clap"
        COMMENT "Staging dist/RetroCap.clap"
    )

    add_executable(ClapLoadSmokeTest
        tests/ClapLoadSmokeTest.cpp
    )
    target_include_directories(ClapLoadSmokeTest PRIVATE
        ${CLAP_INCLUDE_DIR}
    )
    target_compile_definitions(ClapLoadSmokeTest PRIVATE
        RETROCAP_DIST_PATH="${CMAKE_CURRENT_SOURCE_DIR}/dist/RetroCap.clap"
    )
    if(NOT WIN32)
        target_link_libraries(ClapLoadSmokeTest PRIVATE ${CMAKE_DL_LIBS})
    endif()
    retrocap_set_warnings(ClapLoadSmokeTest)
    add_test(NAME ClapLoadSmokeTest COMMAND ClapLoadSmokeTest)
endif()
