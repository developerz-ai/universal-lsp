// A bare name that nothing in its file declares or imports: whether the one
// definition of that name somewhere in the workspace can be what it means is
// a rule of the language (plugins' `receivers.unseen_names`). `Event` in a
// TypeScript module is the DOM's, however unique another module's `Event` is.
#include "analysis/extract/block_scopes.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "python_scopes.hpp"
#include "records.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <array>
#include <string_view>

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

/// What C links by its name alone and PHP looks for in the global namespace too: no
/// type, no member of one.
bool value(DefKind kind) {
    return kind == DefKind::function || kind == DefKind::variable || kind == DefKind::constant;
}

/// `window.open = () => 1`: what the bare name means where nothing else has it.
bool of_the_global_object(const extract::FileFacts& facts, std::uint32_t def) {
    constexpr std::array names{std::string_view{"globalThis"}, std::string_view{"window"},
                               std::string_view{"self"}, std::string_view{"global"}};
    return std::ranges::find(names, extract::given_to(facts, def)) != names.end();
}

} // namespace

Lookup::Reach Lookup::unseen(const NameEntry& e, std::uint32_t enclosing) const {
    const auto& there = rec(e.ref.file);
    const auto& facts = there.surface();
    if (python_class_attribute(self_.language, facts.defs, e.ref.def)) {
        return Reach::no; // `class Outer: class str` is no bare `str` past Outer's body
    }
    const auto visibility = facts.defs.visibility[e.ref.def];
    if (visibility == Visibility::global) {
        const bool scripts = self_.unseen_names == UnseenNames::es_module;
        return !scripts || ws_.one_project(file_, e.ref.file) ? Reach::yes : Reach::maybe;
    }
    if (self_.unseen_names == UnseenNames::es_module &&
        facts.ambient_module(e.ref.def) != extract::kNone) {
        return Reach::no; // of a module that is no file: by an import, or inside it
    }
    const bool here = e.ref.file == file_;
    if (self_.unseen_names == UnseenNames::es_module &&
        !nearness(facts, e.ref.def, here ? place(enclosing) : extract::kNone) &&
        !of_the_global_object(facts, e.ref.def)) {
        return Reach::no; // `kit.open = () => 1`, `later(function open() {})`: no `open`
    }
    if (here) {
        return Reach::yes; // declared here after all: an OCaml or Elm variant, a YAML anchor
    }
    if (visibility == Visibility::private_ && self_.language != "cpp") {
        return Reach::no; // Lua `local function`, Kotlin `private fun`; a C++ class has
                          // its functions in other files than its private members
    }
    if (self_.language == "csharp" && detail::csharp_global(facts, e.ref.def)) {
        if (detail::csharp_kin(ws_, file_, e.ref.file) < CSharpProjects::Kin::linked) {
            return Reach::maybe; // global() leaves out what is unrelated
        }
    }
    const auto around_package = [&](std::string_view outer) {
        const std::string_view own = self_.surface().package;
        return !outer.empty() && own.starts_with(outer) &&
               own.substr(outer.size()).starts_with('.');
    };
    // `B` is not `A::B`, and another language's definition is another symbol.
    const bool plain = there.def_qname[e.ref.def] == there.def_name[e.ref.def];
    const auto likely = plain && there.language == self_.language ? Reach::yes : Reach::maybe;
    switch (self_.unseen_names) {
    case UnseenNames::candidates:
        return Reach::maybe;
    case UnseenNames::workspace:
        return likely;
    case UnseenNames::linker:
        return value(e.kind) ? likely : Reach::maybe;
    case UnseenNames::module:
        return Reach::no;
    case UnseenNames::es_module:
        return there.script ? Reach::maybe : Reach::no;
    case UnseenNames::package:
        if (self_.language == "scala" && around_package(there.surface().package)) {
            return Reach::maybe; // `package a` and `package b` below it is written so too
        }
        if (there.package != self_.package || !seen_bare(self_, there, e.ref.def)) {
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
