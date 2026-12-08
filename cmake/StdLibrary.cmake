# The engine cancels work with C++20's std::jthread and std::stop_token. libc++
# before LLVM 20 — the one in every Xcode through 16 — ships both only behind
# -fexperimental-library (the static libc++experimental.a, nothing loaded at run
# time). Probe the library once: no flag where it has them (libstdc++, the MSVC
# STL, libc++ 20+), the flag where it needs it, a configure error naming the fix
# where it has neither — never a thousand "no type named 'stop_token'" errors at
# build time.
include(CheckCXXSourceCompiles)

set(_ulsp_stop_token_probe [[
#include <stop_token>
#include <thread>
int main() {
    std::stop_source source;
    std::jthread worker([](std::stop_token token) { (void)token.stop_requested(); });
    return source.stop_requested() ? 1 : 0;
}
]])

check_cxx_source_compiles("${_ulsp_stop_token_probe}" ULSP_HAS_STOP_TOKEN)
if(NOT ULSP_HAS_STOP_TOKEN)
    set(CMAKE_REQUIRED_FLAGS -fexperimental-library)
    check_cxx_source_compiles("${_ulsp_stop_token_probe}" ULSP_HAS_EXPERIMENTAL_STOP_TOKEN)
    unset(CMAKE_REQUIRED_FLAGS)
    if(NOT ULSP_HAS_EXPERIMENTAL_STOP_TOKEN)
        message(FATAL_ERROR
            "The C++ standard library of ${CMAKE_CXX_COMPILER} (${CMAKE_CXX_COMPILER_ID} "
            "${CMAKE_CXX_COMPILER_VERSION}) has no std::jthread / std::stop_token, even with "
            "-fexperimental-library. Use GCC >= 10, the MSVC STL, or libc++ >= 18 (Xcode >= 16).")
    endif()
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fexperimental-library>)
    add_link_options(-fexperimental-library)
    message(STATUS "std::stop_token: libc++ ships it as experimental; -fexperimental-library")
endif()
