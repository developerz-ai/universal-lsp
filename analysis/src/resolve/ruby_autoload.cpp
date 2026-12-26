// A Ruby constant by its place in the program. Ruby looks a bare name up in the nesting
// around it, in the ancestors of the class around it, then at the top level. What the top
// level has is the workspace's one definition of that name, or, in a program with an
// autoloader, the one in the file the name spells: `Bank` is app/models/bank.rb, whatever
// `Admin::Bank` and `Ledger::Bank` there are, which no bare `Bank` outside of those modules
// is. That is as sure as a `require` where one file is that place and nothing nearer may
// have the name.
#include "lookup.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

std::optional<SymRef> RubyLookup::home_of(std::string_view constant, std::span<const SymRef> found,
                                          Autoload::Home least) {
    const auto kind = [&](SymRef r) { return rec(r.file).surface().defs.kind[r.def]; };
    std::optional<SymRef> home;
    bool sure = false;
    for (const auto r : found) {
        const auto how = ws_.autoload.home(constant, r.file, lookup_.file_);
        if (how == Autoload::Home::none) {
            continue;
        }
        if (home) {
            return std::nullopt; // two places: which one is loaded, their order says
        }
        home = r;
        // A class and a module of one name are two programs'. Of them the autoloader's is this one;
        // by the load path it may be either.
        sure = how >= least &&
               (how == Autoload::Home::autoloaded ||
                std::ranges::all_of(found, [&](SymRef other) { return kind(other) == kind(r); }));
    }
    return sure ? home : std::nullopt;
}

void RubyLookup::prefer_home(std::string_view constant, std::vector<SymRef>& found) {
    if (found.size() < 2) {
        return;
    }
    if (const auto home = home_of(constant, found, Autoload::Home::load_path)) {
        found = {*home};
    }
}

bool RubyLookup::unseen_test(FileId file) const {
    return ws_.autoload.in_anothers_tests(file, lookup_.file_) &&
           std::ranges::none_of(self_.imports, [&](const ImportResolution& each) {
               return std::ranges::find(each.targets, file) != each.targets.end();
           });
}

bool RubyLookup::in_library(std::uint32_t enclosing) {
    const auto& facts = lookup_.facts_;
    if (enclosing == extract::kNone) {
        return false;
    }
    while (facts.defs.parent[enclosing] != extract::kNone) {
        enclosing = facts.defs.parent[enclosing];
    }
    const auto whole = facts.str(facts.defs.qualified_name[enclosing]);
    const auto name = whole.substr(0, whole.find(self_.sep));
    if (!ruby_constant(name)) {
        return false;
    }
    const auto named = ws_.autoload.library(name);
    if (named != Autoload::Library::part) {
        return named == Autoload::Library::whole;
    }
    // One with a file of its own here is the application's: had a gem defined it, the
    // autoloader would leave that file out.
    return std::ranges::none_of(ws_.names.by_qname(lookup_.consult(name)), [&](const NameEntry& e) {
        ++ws_.candidates_examined;
        return e.family == self_.family &&
               ws_.autoload.home(name, e.ref.file, lookup_.file_) == Autoload::Home::autoloaded;
    });
}

bool RubyLookup::library_may_have(std::string_view constant, std::uint32_t enclosing) {
    return (constant.find(self_.sep) == std::string_view::npos &&
            ws_.autoload.library(constant) == Autoload::Library::whole) ||
           in_library(enclosing);
}

Outcome RubyLookup::rooted(std::string_view path, bool is_path, std::string_view name,
                           RefContext context) {
    if (!path.empty()) {
        return lookup_.member(path, is_path, name, context, extract::kNone, {});
    }
    auto o = lookup_.qualified({}, name, context, extract::kNone);
    if (ws_.autoload.library(name) == Autoload::Library::whole) {
        o.demote();
    }
    return o.found() ? o : Outcome::park(); // a library's
}

Outcome RubyLookup::autoloaded(Sid name, RefContext context, std::uint32_t enclosing) {
    const auto text = ws_.strings.str(name);
    if (!ruby_constant(text)) {
        return {};
    }
    const auto entries = ws_.names.by_qname(name);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        return {};
    }
    std::vector<SymRef> found;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family == self_.family && e.global && lookup_.reachable(e) &&
            accepts(context, e.kind) && lookup_.same_language(e)) {
            found.push_back(e.ref);
        }
    }
    const auto home = home_of(text, found, Autoload::Home::autoloaded);
    if (!home || library_may_have(text, enclosing)) {
        return {};
    }
    if (const auto owner = lookup_.owner_of(enclosing);
        owner && owner->file == lookup_.file_ && unproven_base_may_hold(*owner, text)) {
        return {};
    }
    return Outcome::of({*home}, Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
