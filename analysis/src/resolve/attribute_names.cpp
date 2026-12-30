#include "attribute_names.hpp"

#include "lookup.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {

Outcome named_attribute(Lookup& lookup, Workspace& ws, std::string_view text,
                        std::string_view suffix, std::uint32_t enclosing) {
    const auto whole = std::string(text) + std::string(suffix);
    auto longer = lookup.by_name(whole, extract::RefContext::decorate, enclosing);
    auto own = lookup.by_name(text, extract::RefContext::decorate, enclosing);
    const bool alias =
        own.certain() && std::ranges::all_of(own.targets, [&](SymRef target) {
            const auto& facts = ws.records[target.file].surface();
            return target.def != extract::kNone && facts.str(facts.defs.name[target.def]) != text;
        });
    return alias || !longer.found() ? own : longer;
}

} // namespace ulsp::analysis::resolve
