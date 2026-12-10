# Cross build for Windows on ARM64 with llvm-mingw (https://github.com/mstorsjo/llvm-mingw):
#   cmake -DCMAKE_TOOLCHAIN_FILE=cmake/llvm-mingw-arm64.cmake [-DLLVM_MINGW_ROOT=<dir>] ...
#
# GCC has no usable aarch64-w64-mingw32 target, so ARM64 needs clang with the
# llvm-mingw runtime (libc++, compiler-rt, mingw-w64 CRT for aarch64). Works from
# Linux and from Windows (x64 or ARM64 host) alike. Without LLVM_MINGW_ROOT the
# aarch64-w64-mingw32-* tools must be on the PATH.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR ARM64)

set(LLVM_MINGW_ROOT "$ENV{LLVM_MINGW_ROOT}" CACHE PATH "llvm-mingw installation (contains bin/)")
set(_triple aarch64-w64-mingw32)
if(LLVM_MINGW_ROOT)
    set(_prefix "${LLVM_MINGW_ROOT}/bin/${_triple}-")
    set(CMAKE_FIND_ROOT_PATH "${LLVM_MINGW_ROOT}/${_triple}")
else()
    set(_prefix "${_triple}-")
endif()
if(CMAKE_HOST_WIN32)
    set(_exe ".exe")
else()
    set(_exe "")
endif()

set(CMAKE_C_COMPILER   "${_prefix}clang${_exe}")
set(CMAKE_CXX_COMPILER "${_prefix}clang++${_exe}")
set(CMAKE_RC_COMPILER  "${_prefix}windres${_exe}")

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
