cmake_minimum_required(VERSION 3.20)
project(LogViewer LANGUAGES CXX)
if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(WIN32)
    add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00 WINVER=0x0A00)
endif()
if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
    if(WIN32)
        add_compile_options(-Wno-missing-field-initializers) # Win32 structs {sizeof(x)}
    endif()
endif()

# Platform independent core (no UI, no Win32 dependency)
add_library(lvcore STATIC
    src/core/Encoding.cpp
    src/core/TsvParser.cpp
    src/core/TextParser.cpp
    src/core/LogModel.cpp
    src/core/LogView.cpp
    src/core/Callstack.cpp
    src/core/EditorCommand.cpp
    src/core/EfConnector.cpp
    src/core/Filter.cpp
    src/core/Document.cpp
    src/core/LogNames.cpp
    src/core/RecentFiles.cpp
    src/core/Json.cpp
    src/core/GitHubRelease.cpp
    src/core/Unzip.cpp
    src/core/Selection.cpp
    src/core/TextSearch.cpp
)
target_include_directories(lvcore PUBLIC src)

add_executable(lvdump tools/lvdump.cpp)
target_link_libraries(lvdump PRIVATE lvcore)

enable_testing()
add_executable(core_tests tests/core_tests.cpp)
target_link_libraries(core_tests PRIVATE lvcore)
target_compile_definitions(core_tests PRIVATE LV_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
add_test(NAME core_tests COMMAND core_tests)

# Win32 UI
if(WIN32)
    # Version.h from Version.txt and git, on every build (counterpart of tools/GenerateVersion.ps1)
    set(LV_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
    add_custom_target(lv_version
        COMMAND "${CMAKE_COMMAND}" -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DOUTPUT=${LV_GENERATED_DIR}/Version.h
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateVersion.cmake
        BYPRODUCTS "${LV_GENERATED_DIR}/Version.h"
        COMMENT "Generating Version.h from Version.txt and git"
        VERBATIM)

    add_executable(LogViewer WIN32
        src/win32/main.cpp
        src/win32/MainWindow.cpp
        src/win32/DetailPane.cpp
        src/win32/FilterPopup.cpp
        src/win32/Watcher.cpp
        src/win32/Sidebar.cpp
        src/win32/DragDrop.cpp
        src/win32/Shortcuts.cpp
        src/win32/Toolbar.cpp
        src/win32/AboutDialog.cpp
        src/win32/Updater.cpp
        src/win32/Editor.cpp
        src/win32/SettingsPage.cpp
        src/win32/Credentials.cpp
        src/win32/CommandLine.cpp
        src/win32/SingleInstance.cpp
        src/win32/Theme.cpp
        src/win32/Touch.cpp
        res/LogViewer.rc
    )
    add_dependencies(LogViewer lv_version)
    target_include_directories(LogViewer PRIVATE "${LV_GENERATED_DIR}")
    target_link_libraries(LogViewer PRIVATE lvcore comctl32 comdlg32 shell32 uxtheme advapi32 ole32 uuid
        bcrypt winhttp version # Updater: SHA-256, HTTPS, version resource
        dwmapi)                # Theme: dark title bar
    if(MSVC)
        # The manifest comes from the .rc file
        target_link_options(LogViewer PRIVATE /MANIFEST:NO)
    else()
        # MinGW: one EXE without libstdc++/winpthread DLLs
        target_link_options(LogViewer PRIVATE -municode -static)
    endif()
endif()

# Doxygen documentation (target "docs", not part of ALL), counterpart of the
# Docs project in LogViewer.slnx. LogViewer.dox uses paths relative to the
# source directory and writes to bin/docs; the version fragment goes to
# obj/generated, where LogViewer.dox looks for it.
find_package(Doxygen QUIET)
if(DOXYGEN_FOUND)
    add_custom_target(docs
        COMMAND "${CMAKE_COMMAND}" -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}
                -DOUTPUT=${CMAKE_CURRENT_BINARY_DIR}/generated/Version.h
                -DDOXYFILE=${CMAKE_CURRENT_SOURCE_DIR}/obj/generated/Version.doxyfile
                -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/GenerateVersion.cmake
        COMMAND "${DOXYGEN_EXECUTABLE}" LogViewer.dox
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        COMMENT "Generating Doxygen documentation into bin/docs/html"
        VERBATIM)
endif()
