# Generates Version.h for the CMake build, the counterpart of
# tools/GenerateVersion.ps1 (the pre-build step of the Visual Studio project).
# Both write the same macros, see that script for their meaning.
#
# Runs as a script on every build:
#   cmake -DSOURCE_DIR=<repo> -DOUTPUT=<path of Version.h> [-DDOXYFILE=<path>] -P GenerateVersion.cmake
# With DOXYFILE it also writes the doxygen fragment with PROJECT_NUMBER that
# LogViewer.dox pulls in through @INCLUDE (target "docs").
# configure_file() only touches the file when its content changes, so an
# unchanged repository does not rebuild the resources.

set(VER_MAJOR 0)
set(VER_MINOR 0)
set(VER_PATCH 0)
if(EXISTS "${SOURCE_DIR}/Version.txt")
    file(STRINGS "${SOURCE_DIR}/Version.txt" _lines REGEX "^[ \t]*[0-9]+\\.[0-9]+\\.[0-9]+[ \t]*$" LIMIT_COUNT 1)
    if(_lines MATCHES "([0-9]+)\\.([0-9]+)\\.([0-9]+)")
        set(VER_MAJOR ${CMAKE_MATCH_1})
        set(VER_MINOR ${CMAKE_MATCH_2})
        set(VER_PATCH ${CMAKE_MATCH_3})
    else()
        message(WARNING "Version.txt has no 'major.minor.patch' line, using 0.0.0")
    endif()
else()
    message(WARNING "Version.txt not found, using 0.0.0")
endif()

set(VER_COMMIT_COUNT 0)
set(VER_COMMIT_SHORT unknown)
set(VER_COMMIT_FULL unknown)
set(VER_BRANCH unknown)
set(VER_DIRTY 0)

find_package(Git QUIET)
if(GIT_FOUND)
    macro(_git out)
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${SOURCE_DIR}" ${ARGN}
                        OUTPUT_VARIABLE _o RESULT_VARIABLE _r ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(_r EQUAL 0)
            set(${out} "${_o}")
        else()
            set(${out} "")
        endif()
    endmacro()

    _git(_full rev-parse HEAD)
    if(_full)
        set(VER_COMMIT_FULL "${_full}")
        _git(_short rev-parse --short=7 HEAD)
        if(_short)
            set(VER_COMMIT_SHORT "${_short}")
        else()
            string(SUBSTRING "${_full}" 0 7 VER_COMMIT_SHORT)
        endif()
        _git(_branch symbolic-ref --short -q HEAD)
        if(_branch)
            set(VER_BRANCH "${_branch}")
        else()
            set(VER_BRANCH detached)
        endif()
        _git(_count rev-list --count HEAD)
        if(_count MATCHES "^[0-9]+$")
            if(_count GREATER 65535)
                set(_count 65535)
            endif()
            set(VER_COMMIT_COUNT ${_count})
        endif()
        execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${SOURCE_DIR}" status --porcelain --untracked-files=normal
                        OUTPUT_VARIABLE _status RESULT_VARIABLE _r ERROR_QUIET OUTPUT_STRIP_TRAILING_WHITESPACE)
        if(_r EQUAL 0 AND NOT _status STREQUAL "")
            set(VER_DIRTY 1)
        endif()
    else()
        message(WARNING "${SOURCE_DIR} is not a git repository, the version has no commit information")
    endif()
else()
    message(WARNING "git not found, the version has no commit information")
endif()

if(VER_DIRTY)
    set(VER_DIRTY_SUFFIX " (dirty)")
    set(VER_FILEFLAGS_DIRTY 0x8L)
else()
    set(VER_DIRTY_SUFFIX "")
    set(VER_FILEFLAGS_DIRTY 0x0L)
endif()
set(VER_VERSION_STR "${VER_MAJOR}.${VER_MINOR}.${VER_PATCH}.${VER_COMMIT_COUNT}")

configure_file("${CMAKE_CURRENT_LIST_DIR}/Version.h.in" "${OUTPUT}" @ONLY NEWLINE_STYLE CRLF)

if(DOXYFILE)
    # Same content as New-DoxygenFragment in tools/GenerateVersion.ps1.
    set(_doxy "# Version information for LogViewer.dox.\n#\n# GENERATED FILE - DO NOT EDIT AND DO NOT COMMIT.\n#\n")
    string(APPEND _doxy "# Written by cmake/GenerateVersion.cmake for the target \"docs\" and pulled in by\n")
    string(APPEND _doxy "# LogViewer.dox through \"@INCLUDE = Version.doxyfile\".\n\n")
    string(APPEND _doxy "PROJECT_NUMBER         = \"${VER_VERSION_STR} - ${VER_BRANCH}: ${VER_COMMIT_SHORT}${VER_DIRTY_SUFFIX}\"\n")
    set(_old "")
    if(EXISTS "${DOXYFILE}")
        file(READ "${DOXYFILE}" _old)
    endif()
    if(NOT _old STREQUAL _doxy)
        file(WRITE "${DOXYFILE}" "${_doxy}")
    endif()
endif()
