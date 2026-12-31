#include "attribute_names.hpp"

#include "base_order.hpp"
#include "lookup.hpp"
#include "tri.hpp"

#include <string>
#include <utility>

namespace ulsp::analysis::resolve {

Outcome named_attribute(Lookup& lookup, Workspace& ws, std::string_view text,
                        std::string_view suffix, std::uint32_t enclosing) {
    const auto whole = std::string(text) + std::string(suffix);
    auto longer = lookup.by_name(whole, extract::RefContext::decorate, enclosing);
    auto own = lookup.by_name(text, extract::RefContext::decorate, enclosing);
    const auto short_one = own.definition();
    if (!longer.found() || !short_one) {
        return longer.found() ? longer : own;
    }
    if (own.targets == longer.targets) { // an alias of it, `using Audit = Shop.AuditAttribute;`
        return own;
    }
    const auto is_attribute = [&](SymRef type) {
        return ws.records[type.file].surface().defs.kind[type.def] == extract::DefKind::class_
                   ? BaseOrder(lookup, type).built_on_library(suffix)
                   : Tri::no;
    };
    const auto long_one = longer.definition();
    const auto shorter_is = is_attribute(*short_one);
    const auto longer_is = long_one ? is_attribute(*long_one) : Tri::maybe;
    if (shorter_is != longer_is) {
        return shorter_is > longer_is ? own : longer;
    }
    own.targets.insert(own.targets.end(), longer.targets.begin(), longer.targets.end());
    auto either = Outcome::of(std::move(own.targets), graph::Provenance::resolved);
    either.demote();
    return either;
}

} // namespace ulsp::analysis::resolve
