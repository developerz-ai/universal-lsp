# mimalloc — the allocator for the daemon and cli binaries only. MIT.
# Built from upstream's single-TU static.c. It does NOT override malloc here
# (MI_MALLOC_OVERRIDE is unset): whether the shipped binaries route the global
# allocator through it is decided where those binaries are linked.
#
# Never instrumented: an allocator under ASan hides the very bugs ASan exists to
# find, because ASan can only see allocations made through its own interceptors.
set(_dir "${mimalloc_SOURCE_DIR}")

add_library(vendor_mimalloc STATIC "${_dir}/src/static.c")
add_library(vendor::mimalloc ALIAS vendor_mimalloc)

target_include_directories(vendor_mimalloc SYSTEM PUBLIC "${_dir}/include")
target_compile_definitions(vendor_mimalloc PUBLIC MI_STATIC_LIB)
target_link_libraries(vendor_mimalloc PUBLIC Threads::Threads)
ulsp_third_party_target(vendor_mimalloc)
if(NOT MSVC)
    # In every build: by its types the soak reads what is in use of the heap
    # (scripts/qa/lib/live-heap.gdb.py). One file, and what ships has it in the debug archive.
    target_compile_options(vendor_mimalloc PRIVATE -g)
endif()
