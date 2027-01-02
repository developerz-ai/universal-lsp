// libFuzzer: first byte picks a language, the rest is the file. Extraction
// must not crash, trip a sanitizer, or produce facts pointing outside the input.
// Build (no preset: libFuzzer needs clang):
//   cmake -S . -B build/fuzz -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
//         -DULSP_BUILD_FUZZ=ON -DULSP_SANITIZE=address,undefined
//   cmake --build build/fuzz --target fuzz_extract
//   build/fuzz/tests/analysis/fuzz_extract -max_total_time=120 -timeout=10 <corpus-dir>
// `bin/check --deep` runs it under ASan + UBSan, -fsanitize=function included: grammar
// scanners get a prototyped `external_scanner_create(void)` (cmake/Grammars.cmake).
// With a newer libstdc++ than clang supports, add
// `--gcc-install-dir=<older gcc>` to CMAKE_CXX_FLAGS and CMAKE_EXE_LINKER_FLAGS.
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/error.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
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
    std::string words; // as an index asks for both
    std::string prose;
    // The engine gives each file a limit too. On noise tree-sitter's error recovery has no end of
    // its own: 150 bytes of TSX, most of them quotes, had taken 5 GB after ten minutes.
    const parse::TimeLimit limit(std::chrono::seconds{2});
    const auto facts = [&]() -> ulsp::core::Result<extract::FileFacts> {
        try {
            return extract::extract_file_facts(language, text,
                                               {.registry = &registry,
                                                .stop = {},
                                                .scratch = scope.resource(),
                                                .skip = {},
                                                .words = &words,
                                                .prose = &prose});
        } catch (const ulsp::core::Cancelled& stopped) {
            return ulsp::core::fail(stopped);
        }
    }();
    if (!facts) {
        if (!limit.over()) { // nothing else may stop it
            std::abort();
        }
        return 0;
    }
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
