// The names that every file can see: which of the workspace's definitions one of them may mean.
#include "constructors.hpp"
#include "counted_calls.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "imports.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "python_uses.hpp"
#include "ruby_lookup.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

/// `def` of `facts` is private to the type it is in, and `enclosing` of `here`, another file,
/// is in no part of that (C#'s `partial class`). Of a value of any type at all these languages
/// refuse it, where TypeScript's `any` has it.
bool out_of_reach(Workspace& ws, const extract::FileFacts& facts, const extract::FileFacts& here,
                  SymRef target, FileId file, std::uint32_t enclosing) {
    const auto def = target.def;
    const std::string_view language = facts.language;
    const auto type = facts.defs.parent[def];
    if ((language != "csharp" && language != "java" && language != "kotlin") ||
        type == extract::kNone || !extract::names_type(facts.defs.kind[type])) {
        return false;
    }
    const auto said = facts.defs.visibility[def];
    // A member of a C# class with no word on it is private, one of an interface is not.
    const bool by_default = language == "csharp" && said == extract::Visibility::unspecified &&
                            facts.defs.kind[type] != DefKind::interface &&
                            facts.defs.kind[def] != DefKind::enum_member &&
                            !extract::names_type(facts.defs.kind[def]);
    if (said != extract::Visibility::private_ && !by_default) {
        return false;
    }
    for (auto around = enclosing; around != extract::kNone; around = here.defs.parent[around]) {
        if (language == "csharp") {
            if (extract::names_type(here.defs.kind[around]) &&
                ((file == target.file && around == type) ||
                 detail::parts_of_one(ws, {file, around}, {target.file, type}))) {
                return false;
            }
            continue;
        }
        if (here.str(here.defs.qualified_name[around]) ==
            facts.str(facts.defs.qualified_name[type])) {
            return false;
        }
    }
    return true;
}

} // namespace

bool Lookup::namespace_function(SymRef ref) const {
    const auto& record = rec(ref.file);
    const auto& facts = record.surface();
    if (record.language != "cpp" || !extract::cpp_out_of_line(facts.defs, ref.def)) {
        return false;
    }
    const auto name = facts.str(facts.defs.qualified_name[ref.def]);
    const auto owner = ws_.strings.find(cpp_parent(name));
    return owner && ws_.names.is_namespace(*owner);
}

Outcome Lookup::global(Sid name, RefContext context, bool member, bool instance_only,
                       std::uint32_t enclosing) {
    const auto entries = ws_.names.by_name(name);
    Outcome o;
    std::vector<SymRef> found;
    if (member) {
        SharedPackages(*this).guess(ws_.strings.str(name), context, found);
    }
    if (entries.empty() && found.empty()) {
        o.kind = Outcome::Kind::parked;
        return o;
    }
    const bool ruby_top = self_.language == "ruby" && !member && context != RefContext::call &&
                          ruby_constant(ws_.strings.str(name));
    if (ruby_top) {
        if (auto home = ruby().autoloaded(name, context, enclosing); home.found()) {
            return home;
        }
    }
    // Bounded work per reference whatever the bucket size: a name defined
    // hundreds of times is over the cap before any entry is inspected.
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        o.kind = Outcome::Kind::over_cap;
        o.count = static_cast<std::uint32_t>(entries.size());
        return o;
    }
    // C has no methods: `s->get(s)` calls what the field `get` points to.
    const bool pointer = member && context == RefContext::call && self_.language == "c";
    // A PHP object runs a method that is read, where nothing declares such a property.
    const auto reading = self_.language == "php" ? Reading::either : reading_;
    const auto takes = [&](const NameEntry& e) {
        return accepts(context, e.kind, reading) ||
               (reading == Reading::method && makes_accessor(rec(e.ref.file), e.ref.def));
    };
    bool certain = true;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        // What a function declares is seen in it alone: a field of a table test's struct.
        const bool here = !e.global && member && e.ref.file == file_ &&
                          visible_from(facts_.defs.parent[e.ref.def], enclosing);
        if (e.family != self_.family || !(e.global || here) || !reachable(e) ||
            !(pointer ? e.kind == DefKind::field : takes(e)) || !same_language(e)) {
            continue;
        }
        if (self_.language == "csharp" &&
            detail::csharp_kin(ws_, file_, e.ref.file) == CSharpProjects::Kin::none) {
            continue; // no value of that project comes here
        }
        if (constructor_unmeant(rec(e.ref.file), e.ref.def, context) ||
            (member && !SharedPackages(*this).may_reach(e))) {
            continue;
        }
        const auto& there = rec(e.ref.file).surface();
        if (is_member(there, e.ref.def) != member && !(member && e.kind == DefKind::function)) {
            continue; // bare names never land on members; `x.m` lands on members or functions
        }
        if (member && (e.ref.file != file_ || self_.language == "csharp") &&
            out_of_reach(ws_, there, facts_, e.ref, file_, enclosing)) {
            continue;
        }
        if (PythonUses(*this).of_instances(e.ref)) { // a base that declares it is among them
            const auto one = find_member({e.ref.file, there.defs.parent[e.ref.def]},
                                         ws_.strings.str(name), context, 0);
            if (one && std::ranges::find(*one, e.ref) == one->end()) {
                continue;
            }
        }
        if ((rust_value_ && !rust_reaches(e, context)) ||
            (member && self_.language == "ruby" && ruby().refuses(e.ref))) {
            continue;
        }
        if (!member && e.kind == DefKind::enum_member && names_constants_whole(self_.language) &&
            in_class(rec(e.ref.file).surface(), e.ref.def)) {
            continue; // `red` is no `Color.red`: local() has those of the types around
        }
        if (member && self_.members_only &&
            ((e.kind == DefKind::function && !in_class(rec(e.ref.file).surface(), e.ref.def)) ||
             namespace_function(e.ref))) {
            continue; // C++ `x.f()` / `x->f()` is a member: never a free function
        }
        if (!member && context == RefContext::call && self_.language == "cpp" &&
            cpp().unit().complete() && in_namespace(rec(e.ref.file).surface(), e.ref.def)) {
            continue; // the whole unit was searched: no scope of the call shows it
        }
        // A C# extension method is static, and called on an instance.
        if (instance_only && rec(e.ref.file).is_static(e.ref.def) &&
            (rec(e.ref.file).surface().defs.modifiers[e.ref.def] & extract::modifier::receiver) ==
                0) {
            continue;
        }
        const auto reach = member ? Reach::yes : unseen(e, enclosing);
        if (reach == Reach::no) {
            continue;
        }
        certain = certain && reach == Reach::yes;
        found.push_back(e.ref);
    }
    if (ruby_top) {
        ruby().prefer_home(ws_.strings.str(name), found);
        certain = certain && !ruby().library_may_have(ws_.strings.str(name), enclosing);
    }
    if (context == RefContext::call && self_.language != "cpp") {
        std::vector<SymRef> others; // of another file: no use of theirs is in doubt for it
        move_miscounted(ws_, found, passed_, others);
        if (self_.language == "swift") {
            Overloads(*this).prefer_taking(found);
        }
    }
    certain = cpp_entities(found) || certain;
    o = Outcome::of(std::move(found), Provenance::name_unique);
    if (!certain) {
        o.demote(); // several too: the one that is left of them later is no surer
    }
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked;
    } else if (member && o.kind == Outcome::Kind::resolved) {
        // A unique name behind an untyped receiver is still a guess.
        o.demote();
    }
    return o;
}

} // namespace ulsp::analysis::resolve
