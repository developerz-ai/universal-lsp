# Asio standalone (not Boost) — the daemon's event loop, sockets and timers.
# BSL-1.0.
#
# Separate compilation (ASIO_SEPARATE_COMPILATION): Asio's non-template
# implementation (.ipp — scheduler, reactor) is compiled once, here, as vendored
# code, instead of inline into every one of our TUs that runs an io_context.
# Header-only, GCC's middle-end flow warnings (-Wnull-dereference in
# scheduler::compensating_work_started, inlined into epoll_reactor::perform_io)
# fired inside our TUs at -O2 despite the SYSTEM include: the release build
# failed under -Werror. The generated source includes Asio's implementation and
# nothing of ours, so `ulsp_third_party_target` is honest for it.
set(_asio_src "${CMAKE_BINARY_DIR}/vendor/asio_src.cpp")
file(GENERATE OUTPUT "${_asio_src}" CONTENT "#include <asio/impl/src.hpp>\n")

add_library(vendor_asio STATIC "${_asio_src}")
add_library(vendor::asio ALIAS vendor_asio)

target_include_directories(vendor_asio SYSTEM PUBLIC "${asio_SOURCE_DIR}/include")
target_compile_definitions(vendor_asio PUBLIC ASIO_STANDALONE ASIO_NO_DEPRECATED
                                              ASIO_SEPARATE_COMPILATION)
target_link_libraries(vendor_asio PUBLIC Threads::Threads PRIVATE ulsp_sanitizers)
if(WIN32)
    target_link_libraries(vendor_asio PRIVATE bcrypt mswsock ws2_32)
endif()
ulsp_third_party_target(vendor_asio)
