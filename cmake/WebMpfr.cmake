# GMP and MPFR for the web build, compiled from source with Emscripten (there is no package
# manager to take them from). Only the MPFR reference worker, mj_reference.wasm, links them;
# the page's module does not (see src/app/reference_worker.cpp).
#
# Generic C (--disable-assembly) with 64-bit limbs: wasm32 has native 64-bit integers, and
# 64-bit limbs compute reference orbits about 2.5x faster than GMP's default for a 32-bit
# `long`, 32-bit limbs.
# GMP's configure only picks 64-bit limbs for CPUs it knows; limb=longlong in its environment
# is the setting those CPUs get. Both configure scripts detect the double format by looking
# into a compiled object, which fails for wasm; it is IEEE little endian, and GMP's fallback
# for an unknown format breaks with 64-bit limbs and a 32-bit `long` (mpz_set_d and friends
# fail its tests), so the format is given.
#
# The libraries are installed into a directory whose name carries the versions and a hash of
# the flags (or into MJ_WEB_MPFR_PREFIX). If it already holds them (a previous build, or CI's
# cache) they are used as they are; otherwise ExternalProject builds them during the first
# build (a few minutes: configure scripts are slow under Emscripten).
# Building needs make, m4 and a native C compiler (GMP runs small generators at build time).
include(ExternalProject)

set(MJ_GMP_VERSION 6.3.0)
set(MJ_GMP_SHA256 a3c2b80201b89e68616f4ad30bc66aee4927c3ce50e33929ca819d5c43538898)
set(MJ_MPFR_VERSION 4.2.2)
set(MJ_MPFR_SHA256 b67ba0383ef7e8a8563734e2e889ef5ec3c3b898a01d00fa0a6869ad81c6ce01)

set(mj_wasm_cflags -O2)
set(mj_gmp_configure --host=wasm32-unknown-emscripten --disable-assembly --disable-shared
                     --enable-static --disable-cxx)
set(mj_mpfr_configure --host=wasm32-unknown-emscripten --disable-shared --enable-static
                      --disable-thread-safe --disable-float128 --disable-decimal-float)
string(SHA1 mj_flags_hash "${mj_wasm_cflags} ${mj_gmp_configure} ${mj_mpfr_configure} limb64 ieee")
string(SUBSTRING ${mj_flags_hash} 0 8 mj_flags_hash)
set(MJ_WEB_MPFR_PREFIX "" CACHE PATH
    "Where GMP and MPFR for the web build are installed (built there if missing); empty: \
${FETCHCONTENT_BASE_DIR}/wasm-gmp-<versions>-<flags hash>")
set(mj_prefix ${MJ_WEB_MPFR_PREFIX})
if(NOT mj_prefix)
    set(mj_prefix wasm-gmp-${MJ_GMP_VERSION}-mpfr-${MJ_MPFR_VERSION}-${mj_flags_hash})
    set(mj_prefix ${FETCHCONTENT_BASE_DIR}/${mj_prefix})
endif()

set(mj_libgmp ${mj_prefix}/lib/libgmp.a)
set(mj_libmpfr ${mj_prefix}/lib/libmpfr.a)
add_library(mj_mpfr_web INTERFACE)
file(MAKE_DIRECTORY ${mj_prefix}/include)
target_include_directories(mj_mpfr_web SYSTEM INTERFACE ${mj_prefix}/include)
target_link_libraries(mj_mpfr_web INTERFACE ${mj_libmpfr} ${mj_libgmp})

if(EXISTS ${mj_libmpfr} AND EXISTS ${mj_libgmp} AND EXISTS ${mj_prefix}/include/mpfr.h)
    list(APPEND MJ_DEPENDENCY_REPORT "GMP/MPFR (wasm): found in ${mj_prefix}")
    return()
endif()

find_program(MJ_MAKE NAMES gmake make REQUIRED)
# make's parallelism: CMAKE_BUILD_PARALLEL_LEVEL from the environment, else every core.
if(DEFINED ENV{CMAKE_BUILD_PARALLEL_LEVEL})
    set(mj_jobs $ENV{CMAKE_BUILD_PARALLEL_LEVEL})
else()
    cmake_host_system_information(RESULT mj_jobs QUERY NUMBER_OF_LOGICAL_CORES)
endif()
set(mj_emconfigure ${EMSCRIPTEN_ROOT_PATH}/emconfigure)
set(mj_emmake ${EMSCRIPTEN_ROOT_PATH}/emmake)

ExternalProject_Add(mj_gmp_wasm
    URL https://ftpmirror.gnu.org/gnu/gmp/gmp-${MJ_GMP_VERSION}.tar.xz
        https://ftp.gnu.org/gnu/gmp/gmp-${MJ_GMP_VERSION}.tar.xz
        https://gmplib.org/download/gmp/gmp-${MJ_GMP_VERSION}.tar.xz
    URL_HASH SHA256=${MJ_GMP_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    PREFIX ${CMAKE_BINARY_DIR}/wasm-gmp
    CONFIGURE_COMMAND ${CMAKE_COMMAND} -E env limb=longlong "CFLAGS=${mj_wasm_cflags}"
                      "gmp_cv_c_double_format=IEEE little endian"
                      ${mj_emconfigure} <SOURCE_DIR>/configure ${mj_gmp_configure}
                      --prefix=${mj_prefix}
    BUILD_COMMAND ${mj_emmake} ${MJ_MAKE} -j${mj_jobs}
    INSTALL_COMMAND ${MJ_MAKE} install
    BUILD_BYPRODUCTS ${mj_libgmp}
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON LOG_OUTPUT_ON_FAILURE ON
)

ExternalProject_Add(mj_mpfr_wasm
    DEPENDS mj_gmp_wasm
    URL https://ftpmirror.gnu.org/gnu/mpfr/mpfr-${MJ_MPFR_VERSION}.tar.xz
        https://ftp.gnu.org/gnu/mpfr/mpfr-${MJ_MPFR_VERSION}.tar.xz
        https://www.mpfr.org/mpfr-${MJ_MPFR_VERSION}/mpfr-${MJ_MPFR_VERSION}.tar.xz
    URL_HASH SHA256=${MJ_MPFR_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    PREFIX ${CMAKE_BINARY_DIR}/wasm-mpfr
    CONFIGURE_COMMAND ${CMAKE_COMMAND} -E env "CFLAGS=${mj_wasm_cflags}"
                      "mpfr_cv_c_double_format=IEEE double, little endian"
                      ${mj_emconfigure} <SOURCE_DIR>/configure ${mj_mpfr_configure}
                      --with-gmp=${mj_prefix} --prefix=${mj_prefix}
    BUILD_COMMAND ${mj_emmake} ${MJ_MAKE} -j${mj_jobs}
    INSTALL_COMMAND ${MJ_MAKE} install
    BUILD_BYPRODUCTS ${mj_libmpfr}
    LOG_CONFIGURE ON LOG_BUILD ON LOG_INSTALL ON LOG_OUTPUT_ON_FAILURE ON
)
add_dependencies(mj_mpfr_web mj_mpfr_wasm)
list(APPEND MJ_DEPENDENCY_REPORT "GMP/MPFR (wasm): built from source into ${mj_prefix}")
