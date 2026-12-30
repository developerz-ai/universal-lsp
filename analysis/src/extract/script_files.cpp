// Which files of TypeScript and JavaScript are modules, whose names nobody sees without an import,
// and which definitions are of a module that is no file.
#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <vector>

namespace ulsp::analysis::extract {

std::uint32_t FileFacts::ambient_module(std::uint32_t def) const {
    while (def != kNone &&
           !(defs.kind[def] == DefKind::module && (defs.modifiers[def] & modifier::partial) != 0)) {
        def = defs.parent[def];
    }
    return def;
}

std::vector<std::uint32_t> FileFacts::declared_defaults() const {
    std::vector<std::uint32_t> out;
    const auto& aliases = *namespace_aliases;
    for (std::size_t a = 0; a < aliases.size(); ++a) {
        if (str(aliases.name[a]) != "default" || !made_of(str(aliases.target[a])).empty()) {
            continue;
        }
        const auto [begin, end] = aliases.statement[a];
        // The last one that begins in the statement is what it declares, or is in that.
        const auto after = std::ranges::lower_bound(
            defs.range, end, {}, [](const Range& its) { return its.bytes.begin; });
        if (after == defs.range.begin() || std::prev(after)->bytes.end <= begin) {
            continue; // `export default open;`
        }
        auto def = static_cast<std::uint32_t>(after - defs.range.begin()) - 1U;
        while (defs.parent[def] != kNone) {
            def = defs.parent[def];
        }
        if (defs.name_range[def].bytes.begin >= begin) {
            out.push_back(def);
        }
    }
    std::ranges::sort(out);
    return out;
}

bool FileFacts::is_script() const {
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto parent = defs.parent[d];
        if ((defs.modifiers[d] & modifier::exported) != 0 &&
            (parent == kNone || defs.kind[parent] != DefKind::module)) {
            return false;
        }
    }
    const auto within = [&](std::uint32_t at) { // a `declare module`, or a namespace
        return std::ranges::any_of(std::views::iota(std::size_t{0}, defs.size()), [&](auto d) {
            const auto span = defs.range[d].bytes;
            return defs.kind[d] == DefKind::module && span.begin <= at && at < span.end;
        });
    };
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        if ((imports.conditional[i] & Imports::kCalled) == 0 &&
            !within(imports.range[i].bytes.begin)) {
            return false;
        }
    }
    // What CommonJS hands on, `module.exports = new Till()`, says nothing of its other names.
    return std::ranges::all_of(namespace_aliases->name,
                               [&](StrRef name) { return str(name) == kExports; });
}

} // namespace ulsp::analysis::extract
