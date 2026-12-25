// What a test framework hands a test by name: pytest runs the fixture `store` for `def
// test_total(store)` and passes what it gives. The plugin says which functions those are
// (`@provider`), what names one (`@reference.provided`) and which files' are handed to every
// file below them (`extraction.provider_files`).
#include "providers.hpp"

#include "closed_sets.hpp"
#include "paths.hpp"
#include "records.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::Provenance;

std::vector<FileId> Providers::shared_files() const {
    std::vector<FileId> out;
    for (const auto& name : rules_of(at_.ws_, at_.self_.language).provider_files) {
        const auto stem = paths::stem(name); // one nearer may come, and only import what it hands
        if (std::ranges::find(at_.stems_, stem) == at_.stems_.end()) {
            at_.stems_.emplace_back(stem);
        }
    }
    for (auto dir = paths::dirname(at_.ws_.files.path(at_.file_));; dir = paths::dirname(dir)) {
        for (const auto& name : rules_of(at_.ws_, at_.self_.language).provider_files) {
            const auto path = dir.empty() ? name : std::string(dir) + "/" + name;
            if (const auto file = at_.ws_.files.find(path);
                file && *file != at_.file_ && at_.rec(*file).live) {
                out.push_back(*file);
            }
        }
        if (dir.empty()) {
            return out;
        }
    }
}

std::vector<std::string_view> Providers::own_names(std::span<const SymRef> providers) const {
    std::vector<std::string_view> out;
    for (const auto p : providers) {
        const auto& there = at_.rec(p.file).surface();
        out.push_back(there.str(there.defs.name[p.def]));
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

std::vector<SymRef> Providers::imported(FileId file, std::span<const SymRef> providers,
                                        std::string_view name) {
    auto found = at_.in_exports(std::span(&file, 1), name, RefContext::call).targets;
    std::erase_if(found, [&](SymRef each) {
        return each.file == file || std::ranges::find(providers, each) == providers.end();
    });
    return found;
}

Outcome Providers::handed(std::string_view name, std::uint32_t enclosing) {
    const auto all = at_.ws_.providers(at_.self_.family, at_.consult(name));
    if (all.empty()) {
        return Outcome::park(); // the framework's own, or a plugin's
    }
    const auto names = own_names(all); // `@fixture(name="store") def make_store()`
    // `def store(store)` takes the one further out: not itself, nor one above it in its file,
    // whose name it took.
    const auto itself = [&](SymRef p) {
        return enclosing != extract::kNone && p.file == at_.file_ &&
               at_.self_.def_qname[p.def] == at_.self_.def_qname[enclosing];
    };
    std::vector<SymRef> found;
    const auto add = [&](const std::vector<SymRef>& some) {
        for (const auto each : some) {
            if (!itself(each) && std::ranges::find(all, each) != all.end()) {
                found.push_back(each);
            }
        }
    };
    const auto& defs = at_.facts_.defs;
    for (auto p = enclosing; p != extract::kNone && found.empty(); p = defs.parent[p]) {
        for (std::size_t n = 0; extract::names_type(defs.kind[p]) && n < names.size(); ++n) {
            add(at_.member_of({at_.file_, p}, names[n], RefContext::call, 0));
        }
    }
    std::vector<FileId> files{at_.file_}; // the nearest first
    std::ranges::copy(shared_files(), std::back_inserter(files));
    for (const auto file : files) {
        if (!found.empty()) {
            break;
        }
        for (const auto p : all) { // of several the file has, an `if` says which
            at_.ws_.candidates_examined.step();
            if (p.file == file && !itself(p) && of_module(p)) {
                found.push_back(p);
            }
        }
        for (std::size_t n = 0; found.empty() && n < names.size(); ++n) {
            add(imported(file, all, names[n])); // `from shop.fixtures import store`
        }
    }
    if (!found.empty()) {
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        ClosedSets(at_).of_module(o);
        return o;
    }
    // One no import here shows: a plugin's, which a setting or a package's metadata loads. What
    // stands beside tests, or in another directory's file for its own, is handed to nobody here.
    const auto& shared = rules_of(at_.ws_, at_.self_.language).provider_files;
    for (const auto p : all) {
        const auto& tests = at_.rec(p.file).surface().tests.kind;
        if (p.file != at_.file_ && of_module(p) && std::ranges::none_of(tests, extract::runs) &&
            std::ranges::find(shared, paths::basename(at_.ws_.files.path(p.file))) ==
                shared.end()) {
            found.push_back(p);
        }
    }
    auto o = Outcome::of(std::move(found), Provenance::heuristic);
    o.demote();
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

bool Providers::of_module(SymRef provider) const {
    return at_.rec(provider.file).surface().defs.parent[provider.def] == extract::kNone;
}

std::string_view Providers::handed_as(SymRef provider) const {
    const auto& there = at_.rec(provider.file).surface();
    const auto& tests = there.tests;
    for (std::size_t t = 0; t < tests.size(); ++t) {
        if (tests.def[t] == provider.def && extract::provides(tests.kind[t])) {
            return there.str(tests.name[t]);
        }
    }
    return {};
}

std::vector<std::pair<std::uint32_t, Outcome>> Providers::to_all() {
    std::vector<std::pair<std::uint32_t, Outcome>> out;
    if (rules_of(at_.ws_, at_.self_.language).provider_files.empty() ||
        std::ranges::none_of(at_.facts_.tests.kind, extract::runs)) {
        return out; // no framework of the language hands anything, or nobody takes it
    }
    const auto& defs = at_.facts_.defs;
    const auto in_class = [&](SymRef p) {
        return p.file == at_.file_ && !of_module(p) &&
               extract::names_type(defs.kind[defs.parent[p.def]]);
    };
    auto files = shared_files();
    files.push_back(at_.file_);
    std::set<std::string_view> names;                           // each is handed to every test here
    std::set<std::pair<std::uint32_t, std::string_view>> asked; // by a class, kNone for the file
    std::vector<SymRef> away;                                   // what one of the files may import
    for (const auto p : at_.ws_.providers(at_.self_.family, at_.consult(kEverywhere))) {
        at_.ws_.candidates_examined.step();
        if (in_class(p)) {
            asked.emplace(defs.parent[p.def], handed_as(p));
        } else if (of_module(p) && std::ranges::find(files, p.file) != files.end()) {
            names.insert(handed_as(p));
        } else if (of_module(p)) {
            away.push_back(p);
        }
    }
    const auto functions = own_names(away);
    for (const auto name : functions) {
        at_.consult(name); // a file that brings none of them here may do so later
    }
    for (const auto file : files) {
        const auto& facts = at_.rec(file).surface();
        const bool star = !at_.rec(file).wildcard_imports.empty();
        std::set<std::string_view> bound;
        for (const auto name : facts.imports.bound_names) {
            bound.insert(facts.str(name));
        }
        for (const auto name : functions) {
            if (star || bound.contains(name)) {
                for (const auto p : imported(file, away, name)) {
                    names.insert(handed_as(p));
                }
            }
        }
    }
    // The nearest one of a name is the one that runs, whether or not it says so itself: that is
    // how a directory switches one off. And of a class, its own.
    for (const auto name : names) {
        asked.emplace(extract::kNone, name);
        for (const auto p : at_.ws_.providers(at_.self_.family, at_.consult(name))) {
            at_.ws_.candidates_examined.step();
            if (in_class(p)) {
                asked.emplace(defs.parent[p.def], name);
            }
        }
    }
    for (const auto& [from, name] : asked) {
        if (auto o = handed(name, from); o.found()) {
            out.emplace_back(from, std::move(o));
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
