# Compiles XenonRecomp's output (../ppc-hp5, generated from the user's own XEX
# and never committed) into a static library. Regenerate it with:
#   mkdir -p ppc-hp5
#   tools/XenonRecomp/build/XenonRecomp/XenonRecomp config/hp5/hp5.toml tools/XenonRecomp/XenonUtils/ppc_context.h
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/..)
# Built from the top-level CMakeLists.txt.
set(PPC_DIR ${ROOT}/ppc-hp5)
set(PPC_CONFIG config/hp5/hp5.toml)
file(GLOB PPC_SOURCES ${PPC_DIR}/*.cpp)
if(NOT PPC_SOURCES)
    message(FATAL_ERROR "No generated sources in ${PPC_DIR}. Run XenonRecomp (${PPC_CONFIG}) first.")
endif()

add_library(NfsmwRecompLib STATIC ${PPC_SOURCES})
target_compile_features(NfsmwRecompLib PUBLIC cxx_std_20)
target_include_directories(NfsmwRecompLib PUBLIC
    ${PPC_DIR}
    ${ROOT}/tools/XenonRecomp/XenonUtils
    ${ROOT}/tools/XenonRecomp/thirdparty/simde)
target_compile_options(NfsmwRecompLib PRIVATE
    -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable
    -fno-strict-aliasing)
# SB_GUEST_TSO=ON (not for clang-cl): guest loads and stores ordered as on
# x86 and the 360 (runtime/cpu/guest_tso.h), first of the force-includes so
# its macros are the ones ppc_context.h keeps. On by default: in NFS:
# ProStreet and Undercover (multi-threaded EA engines, as this one) busy
# scenes showed single wrong frames on ARM64 without it.
set(SB_GUEST_TSO_DEFAULT ON)
option(SB_GUEST_TSO "Order the recompiled code's guest memory accesses as on x86 (acquire loads, release stores)" ${SB_GUEST_TSO_DEFAULT})
if(SB_GUEST_TSO AND NOT SB_MSVC_FRONTEND)
    target_compile_options(NfsmwRecompLib BEFORE PRIVATE "SHELL:-include \"${ROOT}/runtime/cpu/guest_tso.h\"")
endif()
if(SB_MSVC_FRONTEND)
    # clang-cl has no -include: /FI, in the same order. The last, on
    # Windows only, aligns the guest's jmp_bufs for the CRT's setjmp
    # (runtime/platform/win32/guest_setjmp.h).
    target_compile_options(NfsmwRecompLib PRIVATE
        "/FI${ROOT}/runtime/cpu/indirect.h"
        "/FI${ROOT}/runtime/cpu/guest_time.h"
        "/FI${ROOT}/runtime/cpu/guest_mmio.h"
        "/FI${ROOT}/runtime/platform/win32/guest_setjmp.h")
else()
    target_compile_options(NfsmwRecompLib PRIVATE
        # Checked indirect calls (runtime/cpu/indirect.cpp). SHELL: keeps each
        # -include with its file (CMake drops a repeated plain -include).
        "SHELL:-include \"${ROOT}/runtime/cpu/indirect.h\""
        # mftb reads the game's clock, which stands still while it's suspended.
        "SHELL:-include \"${ROOT}/runtime/cpu/guest_time.h\""
        # MMIO stores (after eieio) to the XMA registers reach the decoder.
        "SHELL:-include \"${ROOT}/runtime/cpu/guest_mmio.h\"")
endif()
if(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    if(SB_MSVC_FRONTEND)
        target_compile_options(NfsmwRecompLib PRIVATE /clang:-march=x86-64-v3)
    else()
        target_compile_options(NfsmwRecompLib PRIVATE -march=x86-64-v3)
    endif()
endif()
if(IOS)
    target_compile_options(NfsmwRecompLib PRIVATE -mcpu=apple-a15)
endif()

# The runtime's region layer (runtime/region/) still has a second-release
# path (NFS: Most Wanted's PAL code beside the USA's); this game has one
# release, so it is never linked.
set(SB_HAVE_PAL_ES OFF CACHE INTERNAL "a second release's code is linked")
