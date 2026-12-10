# Cross-compiling for 64-bit Windows with MinGW-w64 on Linux (pacman -S mingw-w64-gcc): the
# mingw preset, and cmake/mingw/build-deps.sh for the dependencies' own CMake builds.
#
# Libraries come from the prefix that build-deps.sh fills (MJ_MINGW_PREFIX, default
# build/mingw-deps) and from the MinGW sysroot, never from the host. Executables are linked
# fully static (libgcc, libstdc++, winpthreads), so they need no DLLs next to them.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

set(MJ_MINGW_HOST x86_64-w64-mingw32)
set(CMAKE_C_COMPILER ${MJ_MINGW_HOST}-gcc)
set(CMAKE_CXX_COMPILER ${MJ_MINGW_HOST}-g++)
set(CMAKE_RC_COMPILER ${MJ_MINGW_HOST}-windres)

# Also read in every try_compile, where only the environment and this file are seen.
if(NOT MJ_MINGW_PREFIX)
    if(DEFINED ENV{MJ_MINGW_PREFIX})
        set(MJ_MINGW_PREFIX $ENV{MJ_MINGW_PREFIX})
    else()
        cmake_path(ABSOLUTE_PATH CMAKE_CURRENT_LIST_DIR NORMALIZE OUTPUT_VARIABLE MJ_MINGW_PREFIX)
        cmake_path(APPEND MJ_MINGW_PREFIX ../../build/mingw-deps)
        cmake_path(NORMAL_PATH MJ_MINGW_PREFIX)
    endif()
endif()

set(CMAKE_FIND_ROOT_PATH ${MJ_MINGW_PREFIX} /usr/${MJ_MINGW_HOST})
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
# Prefer static archives (libfoo.a) over import libraries (libfoo.dll.a).
set(CMAKE_FIND_LIBRARY_SUFFIXES .a .lib)

# pkg-config (FFmpeg, MPFR): only the prefix's .pc files, with the static libraries'
# dependencies (Libs.private).
set(ENV{PKG_CONFIG_LIBDIR} ${MJ_MINGW_PREFIX}/lib/pkgconfig)
set(ENV{PKG_CONFIG_PATH} "")
set(PKG_CONFIG_ARGN --static CACHE STRING "Arguments for pkg-config")

set(CMAKE_EXE_LINKER_FLAGS_INIT -static)

# ctest runs the test executables under wine, if it is installed.
find_program(MJ_WINE wine)
if(MJ_WINE)
    set(CMAKE_CROSSCOMPILING_EMULATOR ${MJ_WINE})
endif()
