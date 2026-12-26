#include "companions.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::kNone;
using extract::RefContext;

bool Companions::is_object(SymRef target) const {
    if (target.def == kNone) {
        return false;
    }
    const auto& record = ws_.records[target.file];
    return extract::names_type(record.surface().defs.kind[target.def]) &&
           record.is_static(target.def); // plugins/scala/plugin.lua: the word `object`
}

bool Companions::applies(SymRef object) const {
    const auto& record = ws_.records[object.file];
    const auto name = ws_.strings.find("apply");
    return name && std::ranges::any_of(record.by_name.find(*name), [&](std::uint32_t row) {
               return record.surface().defs.parent[row] == object.def;
           });
}

bool Companions::reached_by_name(SymRef target) const {
    const auto parent = ws_.records[target.file].surface().defs.parent[target.def];
    return parent == kNone || is_object({target.file, parent}) ||
           !extract::names_type(ws_.records[target.file].surface().defs.kind[parent]) ||
           ws_.records[target.file].surface().defs.kind[parent] == extract::DefKind::enum_;
}

Outcome Companions::meant(Outcome o, RefContext context) const {
    const auto object = [&](SymRef t) { return is_object(t); };
    const auto objects = std::ranges::count_if(o.targets, object);
    if (o.targets.size() < 2 || objects == 0 ||
        static_cast<std::size_t>(objects) == o.targets.size()) {
        return o;
    }
    const bool type = context == RefContext::type || context == RefContext::inherit ||
                      context == RefContext::instantiate;
    const bool wants_object =
        !type && (context != RefContext::call || std::ranges::any_of(o.targets, [&](SymRef t) {
                      return is_object(t) && applies(t);
                  }));
    std::erase_if(o.targets, [&](SymRef t) { return is_object(t) != wants_object; });
    const bool in_doubt = o.in_doubt;
    o = Outcome::of(std::move(o.targets), graph::Provenance::resolved);
    if (in_doubt) {
        o.demote();
    }
    return o;
}

} // namespace ulsp::analysis::resolve
