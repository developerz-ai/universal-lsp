// Classes that make an instance for a call on the class (plugin.lua `actions`): Action Mailer's
// `UserMailer.welcome(user)` runs `welcome` of a new UserMailer, by a `method_missing` that no
// project shows. Only what is public is called so.
#include "lookup.hpp"
#include "quoted_programs.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using extract::Visibility;
using graph::Provenance;

std::string_view RubyLookup::called_class(std::uint32_t ref, std::string_view receiver,
                                          const std::vector<std::string>& through) const {
    const auto& refs = lookup_.facts_.refs;
    if (receiver != "?") {
        return receiver;
    }
    if (refs.receiver_via[ref] != extract::TypeVia::member_path) {
        return {};
    }
    // `UserMailer . with()`: what `with` of the class itself gives.
    auto path = lookup_.facts_.str(refs.receiver_type[ref]);
    const auto cut = path.rfind(' ');
    const auto step = path.substr(cut + 1); // npos + 1 is 0
    if (cut == std::string_view::npos || !step.ends_with("()") ||
        std::ranges::find(through, step.substr(0, step.size() - 2)) == through.end()) {
        return {};
    }
    path = path.substr(0, cut);
    const auto first = extract::first_step(path);
    return path.substr(std::min(first + 1, path.size())) == extract::kClassItself
               ? path.substr(0, first)
               : std::string_view{};
}

void RubyLookup::action_call(std::uint32_t ref, std::string_view receiver, Outcome& o) {
    const auto* language = ws_.languages.find("ruby");
    if (language == nullptr || language->spec().actions.bases.empty()) {
        return;
    }
    const auto& actions = language->spec().actions;
    const auto cls = called_class(ref, receiver, actions.through);
    const auto name = lookup_.facts_.str(lookup_.facts_.refs.name[ref]);
    const auto known = ws_.strings.find(name);
    // `Order.where(...)`: a method that nothing here defines is asked for nowhere.
    if (!ruby_constant(cls.substr(cls.starts_with("::") ? 2 : 0)) || !known ||
        std::ranges::none_of(ws_.names.by_name(*known),
                             [](const NameEntry& e) { return e.kind == DefKind::method; })) {
        return;
    }
    const auto type = lookup_.types_named(cls, scope_of(lookup_.facts_, ref));
    if (!type.definition() || type.provenance != Provenance::resolved ||
        !built_on_one(type.targets.front(), actions.bases)) {
        return;
    }
    const auto side = std::exchange(on_class_, false);
    auto found = lookup_.member_of(type.targets.front(), name, RefContext::call, 0);
    const bool doubt = doubts_.contains(question(name, type.targets.front(), RefContext::call));
    on_class_ = side;
    std::erase_if(found, [this](SymRef m) {
        const auto access = rec(m.file).surface().defs.visibility[m.def];
        return access == Visibility::private_ || access == Visibility::protected_;
    });
    if (found.empty()) {
        return;
    }
    o = Outcome::of(std::move(found), Provenance::resolved);
    if (doubt) {
        o.demote();
    }
}

} // namespace ulsp::analysis::resolve
