// Which files of TypeScript and JavaScript are modules, whose names nobody sees without an import,
// and which definitions are of a module that is no file.
#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstddef>
#include <ranges>

namespace ulsp::analysis::extract {

std::uint32_t FileFacts::ambient_module(std::uint32_t def) const {
    while (def != kNone &&
           !(defs.kind[def] == DefKind::module && (defs.modifiers[def] & modifier::partial) != 0)) {
        def = defs.parent[def];
    }
    return def;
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
    return namespace_aliases->size() == 0;
}

} // namespace ulsp::analysis::extract
