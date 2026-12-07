# Asio standalone (not Boost) — the daemon's event loop, sockets and timers.
# BSL-1.0. Header-only.
add_library(vendor_asio INTERFACE)
add_library(vendor::asio ALIAS vendor_asio)

target_include_directories(vendor_asio SYSTEM INTERFACE "${ULSP_THIRD_PARTY}/asio/include")
target_compile_definitions(vendor_asio INTERFACE ASIO_STANDALONE ASIO_NO_DEPRECATED)
target_link_libraries(vendor_asio INTERFACE Threads::Threads)
