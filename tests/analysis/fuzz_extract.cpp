// libFuzzer: first byte picks a language, the rest is the file. Extraction
// must not crash, trip a sanitizer, or produce facts pointing outside the input.
// Build (no preset: libFuzzer needs clang):
//   cmake -S . -B build/fuzz -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
//         -DULSP_BUILD_FUZZ=ON -DULSP_SANITIZE=address
//   cmake --build build/fuzz --target fuzz_extract
//   build/fuzz/tests/analysis/fuzz_extract -max_total_time=120 -timeout=10 <corpus-dir>
// Clang ASan+UBSan is intentional here: vendored scanner.c files define
// create/destroy/scan/serialize/deserialize with empty `()`, an unprototyped C
// function type distinct from tree-sitter's prototyped callbacks such as
// `void *(*create)(void)`. The generated prototype header conforms them before
// the call through parser.c; an unprototyped callback makes -fsanitize=function
// report a call through an incorrect function type.
// With a newer libstdc++ than clang supports, add `--gcc-install-dir=<older gcc>`
// to CMAKE_CXX_FLAGS and CMAKE_EXE_LINKER_FLAGS.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/arena.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    using namespace ulsp::analysis;
    if (size == 0) {
        return 0;
    }
    const auto& registry = parse::LanguageRegistry::builtin();
    const auto languages = registry.languages();
    const auto& language = *languages[data[0] % languages.size()];
    const std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);

    const ulsp::core::ArenaScope scope;
    auto facts = extract::extract_file_facts(
        language, text,
        {.registry = &registry, .stop = {}, .scratch = scope.resource(), .skip = {}});
    const auto& f = facts.value();
    for (const auto& r : f.defs.range) {
        if (r.bytes.end > text.size() || r.bytes.begin > r.bytes.end) {
            std::abort();
        }
    }
    for (const auto& r : f.refs.range) {
        if (r.bytes.end > text.size() || r.bytes.begin > r.bytes.end) {
            std::abort();
        }
    }
    return 0;
}
