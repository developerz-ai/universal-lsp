// A bare name that nothing in its file declares or imports: whether the one
// definition of that name somewhere in the workspace can be what it means is
// a rule of the language (plugins' `receivers.unseen_names`). `Event` in a
// TypeScript module is the DOM's, however unique another module's `Event` is.
#include "lookup.hpp"
#include "records.hpp"

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::UnseenNames;
using extract::Visibility;

namespace {

/// `def` is a namespace or is declared in one.
bool in_space(const extract::FileFacts& facts, std::uint32_t def) {
    for (; def != extract::kNone; def = facts.defs.parent[def]) {
        if (facts.defs.kind[def] == DefKind::module) {
            return true;
        }
    }
    return false;
}

bool value(DefKind kind) {
    return kind == DefKind::function || kind == DefKind::variable || kind == DefKind::constant;
}

} // namespace

Lookup::Reach Lookup::unseen(const NameEntry& e, std::uint32_t enclosing) const {
    const auto& there = rec(e.ref.file);
    const auto& facts = there.surface();
    const auto visibility = facts.defs.visibility[e.ref.def];
    if (visibility == Visibility::global) {
        return Reach::yes;
    }
    if (e.ref.file == file_) {
        if (self_.language == "rust" &&
            (rust_associated(self_, e.ref.def) ||
             (value(e.kind) && !in_class(facts, e.ref.def) &&
              !visible_from(facts.defs.parent[e.ref.def], enclosing)))) {
            return Reach::no; // a type's own, or another module's
        }
        return Reach::yes; // declared here after all: an OCaml or Elm variant, a YAML anchor
    }
    if (visibility == Visibility::private_) {
        return Reach::no; // Lua `local function`, Kotlin `private fun`
    }
    // `B` is not `A::B`, and another language's definition is another symbol.
    const bool plain = there.def_qname[e.ref.def] == there.def_name[e.ref.def];
    const auto likely = plain && there.language == self_.language ? Reach::yes : Reach::maybe;
    switch (self_.unseen_names) {
    case UnseenNames::candidates:
        return Reach::maybe;
    case UnseenNames::workspace:
        return likely;
    case UnseenNames::linker:
        return e.kind == DefKind::function || e.kind == DefKind::variable ? likely : Reach::maybe;
    case UnseenNames::module:
        return Reach::no;
    case UnseenNames::es_module:
        return there.script ? Reach::maybe : Reach::no;
    case UnseenNames::package:
        if (there.package != self_.package) {
            return Reach::no;
        }
        return plain ? Reach::yes : Reach::maybe;
    case UnseenNames::namespace_:
        // A class is looked up in the reference's namespace alone.
        return in_space(facts, e.ref.def) || (!value(e.kind) && in_space(facts_, enclosing))
                   ? Reach::no
                   : likely;
    }
    return Reach::maybe;
}

} // namespace ulsp::analysis::resolve
