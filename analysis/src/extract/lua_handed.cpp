#include "lua_handed.hpp"

#include "analysis/extract/rules.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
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

/// Whether a statement of the file's own gives it another environment: `_ENV = kit`, `local _ENV =
/// {}`. One in a function or a `do` is for what stands in there.
bool sets_environment(TSNode root, std::string_view source) {
    constexpr std::string_view kEnvironment = "_ENV";
    if (source.find(kEnvironment) == std::string_view::npos) {
        return false;
    }
    for (const TSNode statement : parse::named_children(root)) {
        const TSNode sets = parse::type_of(statement) == "variable_declaration"
                                ? ts_node_named_child(statement, 0)
                                : statement;
        if (parse::type_of(sets) == "assignment_statement" &&
            std::ranges::any_of(
                parse::named_children(ts_node_named_child(sets, 0)),
                [&](TSNode name) { return parse::node_text(name, source) == kEnvironment; })) {
            return true;
        }
    }
    return false;
}

} // namespace

void mark_handed(FileFacts& f, TSNode root, std::string_view source) {
    std::vector<std::uint32_t> given;      // names, each of which `strings` holds once
    const bool sets = f.language == "lua"; // Luau has no such words
    bool environment = sets && sets_environment(root, source);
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
