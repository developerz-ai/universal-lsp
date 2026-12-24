# libFuzzer targets — built only with -DULSP_BUILD_FUZZ=ON under clang, run by
# hand or by a fuzzing lane, never by ctest:
#   cmake -S . -B build/fuzz -G Ninja -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang \
#         -DULSP_BUILD_FUZZ=ON -DULSP_SANITIZE=address,undefined
#   cmake --build build/fuzz --target fuzz_jsonrpc && build/fuzz/tests/engine/fuzz/fuzz_jsonrpc -close_fd_mask=2
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "ULSP_BUILD_FUZZ needs clang for libFuzzer; "
                        "configure with -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_C_COMPILER=clang")
endif()

add_executable(fuzz_jsonrpc fuzz_jsonrpc.cpp)
target_compile_options(fuzz_jsonrpc PRIVATE -fsanitize=fuzzer)
target_link_options(fuzz_jsonrpc PRIVATE -fsanitize=fuzzer)
target_link_libraries(fuzz_jsonrpc PRIVATE ulsp::engine ulsp_warnings ulsp_sanitizers)

# The agent hook's pattern reader (engine-private, engine/src/cli/hook_hint.hpp).
add_executable(fuzz_hook_pattern fuzz_hook_pattern.cpp)
target_include_directories(fuzz_hook_pattern PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_options(fuzz_hook_pattern PRIVATE -fsanitize=fuzzer)
target_link_options(fuzz_hook_pattern PRIVATE -fsanitize=fuzzer)
target_link_libraries(fuzz_hook_pattern PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)

# Ignore files come from the repository being indexed, not from us.
add_executable(fuzz_gitignore fuzz_gitignore.cpp)
target_compile_options(fuzz_gitignore PRIVATE -fsanitize=fuzzer)
target_link_options(fuzz_gitignore PRIVATE -fsanitize=fuzzer)
target_link_libraries(fuzz_gitignore PRIVATE ulsp::engine ulsp_warnings ulsp_sanitizers)

# So does `.git/index`, a binary file.
add_executable(fuzz_git_index fuzz_git_index.cpp)
target_compile_options(fuzz_git_index PRIVATE -fsanitize=fuzzer)
target_link_options(fuzz_git_index PRIVATE -fsanitize=fuzzer)
target_link_libraries(fuzz_git_index PRIVATE ulsp::engine ulsp_warnings ulsp_sanitizers)

# The wire boundary: UTF-16 columns against bytes, on any text.
add_executable(fuzz_position fuzz_position.cpp)
target_compile_options(fuzz_position PRIVATE -fsanitize=fuzzer)
target_link_options(fuzz_position PRIVATE -fsanitize=fuzzer)
target_link_libraries(fuzz_position PRIVATE ulsp::engine ulsp_warnings ulsp_sanitizers)

# What a repository holds beside its sources, each written by whoever wrote the repository.
add_executable(fuzz_repo_files fuzz_repo_files.cpp)
target_include_directories(fuzz_repo_files PRIVATE ${PROJECT_SOURCE_DIR}/engine/src
                           ${PROJECT_SOURCE_DIR}/analysis/src)
target_compile_options(fuzz_repo_files PRIVATE -fsanitize=fuzzer)
target_link_options(fuzz_repo_files PRIVATE -fsanitize=fuzzer)
target_link_libraries(fuzz_repo_files PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)

# What the updater and the plugin installer download, before it is proven to be anything.
add_executable(fuzz_download fuzz_download.cpp)
target_compile_options(fuzz_download PRIVATE -fsanitize=fuzzer)
target_link_options(fuzz_download PRIVATE -fsanitize=fuzzer)
target_link_libraries(fuzz_download PRIVATE ulsp::install ulsp::update ulsp_warnings ulsp_sanitizers)
