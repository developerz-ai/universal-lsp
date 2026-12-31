#include "lua_handed.hpp"

#include "analysis/extract/rules.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <cstdint>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// What is read at `at` is given to its own name: `open = open`, `Till.open = open`.
bool keeps_its_name(std::string_view source, Span at) {
    const auto equals = skip_back(source, at.begin, space);
    if (equals == 0 || source[equals - 1] != '=') {
        return false;
    }
    auto before = source.substr(0, skip_back(source, equals - 1, space));
    const auto name = source.substr(at.begin, at.end - at.begin);
    if (!before.ends_with(name)) {
        return false;
    }
    before.remove_suffix(name.size());
    return before.empty() || !ident(before.back());
}

} // namespace

void mark_handed(FileFacts& f, std::string_view source) {
    std::vector<std::uint32_t> given;      // names, each of which `strings` holds once
    const bool sets = f.language == "lua"; // Luau has no such words
    bool environment = sets && source.find("_ENV") != std::string_view::npos;
    const auto& refs = f.refs;
    for (std::size_t r = 0; r < refs.size(); ++r) {
        if (refs.receiver[r].length != 0) {
            continue;
        }
        if (refs.context[r] == RefContext::call) {
            environment = environment || (sets && f.str(refs.name[r]) == "module");
        } else if (refs.context[r] == RefContext::read &&
                   keeps_its_name(source, refs.range[r].bytes)) {
            given.push_back(refs.name[r].offset);
        }
    }
    std::ranges::sort(given);
    auto& defs = f.defs;
    for (std::size_t d = 0; d < defs.size(); ++d) {
        const bool bare = defs.parent[d] == kNone &&
                          defs.qualified_name[d].length == defs.name[d].length &&
                          (callable(defs.kind[d]) || holds_value(defs.kind[d]));
        const bool global = defs.visibility[d] == Visibility::unspecified;
        if (bare &&
            ((environment && global) || std::ranges::binary_search(given, defs.name[d].offset))) {
            defs.modifiers[d] |= modifier::handed;
        }
    }
}

} // namespace ulsp::analysis::extract::detail
