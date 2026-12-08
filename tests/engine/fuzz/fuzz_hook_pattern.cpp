// libFuzzer: arbitrary bytes -> the agent hook's pattern reader and hint
// renderer (engine/src/cli/hook_hint.hpp). The first byte picks regex or
// glob; the rest is the model-written pattern. A finding is a crash, a
// sanitizer report, a hang, or a broken invariant: every word must be an
// ASCII identifier of 3..max_identifier_length bytes, at most 3 of them, and
// the hint must stay under its cap and be valid JSON once wrapped.
#include "cli/hook_hint.hpp"
#include "engine/core/error.hpp"
#include "engine/rpc/json.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace {

bool identifier(std::string_view w) {
    if (w.size() < 3 || w.size() > ulsp::cli::max_identifier_length) {
        return false;
    }
    for (const char c : w) {
        const bool ok =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (!ok) {
            return false;
        }
    }
    return !(w.front() >= '0' && w.front() <= '9');
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const std::string_view bytes(reinterpret_cast<const char*>(data), size);
    const auto kind = (static_cast<unsigned char>(bytes.front()) & 1U) != 0
                          ? ulsp::cli::PatternKind::glob
                          : ulsp::cli::PatternKind::regex;
    const auto words = ulsp::cli::pattern_identifiers(bytes.substr(1), kind);
    if (words.size() > 3) {
        std::abort();
    }
    std::vector<ulsp::cli::HintMatch> matches;
    for (const auto& w : words) {
        if (!identifier(w)) {
            std::abort();
        }
        // The pattern's raw bytes as the location: the renderer must not care.
        matches.push_back({w, {{"function", w, std::string(bytes.substr(1)), "#000000"}}, 2});
    }
    // The pattern doubles as a workspace root: any bytes, any length.
    const std::string hint = ulsp::cli::hint_text(matches, bytes.substr(1));
    if (hint.size() > ulsp::cli::max_hint_chars) {
        std::abort();
    }
    std::string json;
    try {
        json = ulsp::cli::hook_output(hint);
    } catch (const ulsp::core::InvariantError&) {
        return 0; // invalid UTF-8 is refused by the writer (the hook fails open), never emitted
    }
    (void)ulsp::rpc::JsonDoc::parse(json); // what was written must read back
    return 0;
}
