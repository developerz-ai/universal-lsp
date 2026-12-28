// What a test framework hands a test by name: pytest runs the fixture `store` for `def
// test_total(store)` and passes what it gives. The plugin says which functions those are
// (`@provider`), what names one (`@reference.provided`) and which files' are handed to every
// file below them (`extraction.provider_files`). In Ruby one is a factory: `create(:till)` is given
// what `factory :till` makes.
#include "providers.hpp"

#include "analysis/index/symbol_table.hpp"
#include "closed_sets.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "ruby_lookup.hpp"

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

ProvidedAs& Providers::provided(std::string_view name) {
    auto& ws = at_.ws_;
    const auto [known, fresh] = ws.provided.try_emplace({at_.self_.family, at_.consult(name)});
    auto& out = known->second;
    if (fresh) {
        out.all = ws.providers(known->first.first, known->first.second);
        for (const auto p : out.all) {
            ws.candidates_examined.step();
            out.by_file[p.file].push_back(p);
            out.names.insert(ws.strings.str(at_.rec(p.file).def_name[p.def]));
        }
    }
    return out;
}

const std::vector<SymRef>& Providers::of_plugins(ProvidedAs& given) const {
    if (!given.of_plugins) {
        std::vector<SymRef> out;
        std::ranges::copy_if(given.all, std::back_inserter(out), [&](SymRef p) {
            at_.ws_.candidates_examined.step();
            const auto& there = at_.rec(p.file);
            const auto& shared = rules_of(at_.ws_, there.language).provider_files;
            const auto file = paths::basename(at_.ws_.files.path(p.file));
            return of_module(p) &&
                   std::ranges::none_of(there.surface().tests.kind, extract::runs) &&
                   std::ranges::find(shared, file) == shared.end();
        });
        given.of_plugins = std::move(out);
    }
    return *given.of_plugins;
}

std::vector<SymRef> Providers::imported(FileId file, const ProvidedAs& providers,
                                        std::string_view name) {
    auto found = at_.in_exports(std::span(&file, 1), name, RefContext::call).targets;
    std::erase_if(found,
                  [&](SymRef each) { return each.file == file || !providers.contains(each); });
    return found;
}

Outcome Providers::factory(std::string_view name) {
    std::vector<SymRef> found;
    for (const auto each : provided(name).all) {
        if (found.size() > kCandidateCap) {
            break; // too many to name, however many more there are
        }
        at_.ws_.candidates_examined.step();
        if (!at_.ruby().unseen_test(each.file)) {
            found.push_back(each);
        }
    }
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    // `build(:till)` of a model is a method of its own, most likely.
    const auto flags = index::path_flags(at_.ws_.files.path(at_.file_));
    if ((flags & index::symbol_flags::test) == 0 &&
        std::ranges::none_of(at_.facts_.tests.kind, extract::provides)) {
        o.demote();
    }
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

std::vector<std::pair<std::uint32_t, Outcome>> Providers::built_on() const {
    std::vector<std::pair<std::uint32_t, Outcome>> out;
    const auto& tests = at_.facts_.tests;
    const auto& ranges = at_.facts_.defs.range;
    std::vector<std::uint32_t> open;
    for (std::size_t t = 0; t < tests.size(); ++t) { // in the order they stand in
        const auto def = tests.def[t];
        if (!extract::provides(tests.kind[t]) || def == extract::kNone) {
            continue;
        }
        while (!open.empty() && ranges[open.back()].bytes.end <= ranges[def].bytes.begin) {
            open.pop_back();
        }
        if (!open.empty() && open.back() == def) {
            continue; // by another name
        }
        if (!open.empty()) {
            out.emplace_back(def, Outcome::of({{at_.file_, open.back()}}, Provenance::resolved));
        }
        open.push_back(def);
    }
    return out;
}

Outcome Providers::handed(std::string_view name, std::uint32_t enclosing) {
    if (at_.self_.language == "ruby") {
        return factory(name);
    }
    auto& given = provided(name);
    if (given.all.empty()) {
        return Outcome::park(); // the framework's own, or a plugin's
    }
    // `def store(store)` takes the one further out: not itself, nor one above it in its file,
    // whose name it took.
    const auto itself = [&](SymRef p) {
        return enclosing != extract::kNone && p.file == at_.file_ &&
               at_.self_.def_qname[p.def] == at_.self_.def_qname[enclosing];
    };
    std::vector<SymRef> found;
    const auto add = [&](const std::vector<SymRef>& some) {
        for (const auto each : some) {
            if (!itself(each) && given.contains(each)) {
                found.push_back(each);
            }
        }
    };
    const auto& defs = at_.facts_.defs;
    for (auto p = enclosing; p != extract::kNone && found.empty(); p = defs.parent[p]) {
        if (!extract::names_type(defs.kind[p])) {
            continue;
        }
        for (const auto own : given.names) { // `@fixture(name="store") def make_store()`
            add(at_.member_of({at_.file_, p}, own, RefContext::call, 0));
        }
    }
    std::vector<FileId> files{at_.file_}; // the nearest first
    std::ranges::copy(shared_files(), std::back_inserter(files));
    for (const auto file : files) {
        if (!found.empty()) {
            break;
        }
        for (const auto p : given.of(file)) { // of several the file has, an `if` says which
            at_.ws_.candidates_examined.step();
            if (!itself(p) && of_module(p)) {
                found.push_back(p);
            }
        }
        for (const auto own : given.names) { // `from shop.fixtures import store`
            if (!found.empty()) {
                break;
            }
            add(imported(file, given, own));
        }
    }
    if (!found.empty()) {
        auto o = Outcome::of(std::move(found), Provenance::resolved);
        ClosedSets(at_).of_module(o);
        return o;
    }
    for (const auto p : of_plugins(given)) {
        if (found.size() > kCandidateCap) {
            break; // too many to name, however many more there are
        }
        if (p.file != at_.file_) {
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
    if (at_.self_.language == "ruby") {
        return built_on();
    }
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
    for (const auto file : files) {
        at_.consult(brought_by(at_.ws_.files.path(file)));
    }
    files.push_back(at_.file_);
    std::set<std::string_view> names;                           // each is handed to every test here
    std::set<std::pair<std::uint32_t, std::string_view>> asked; // by a class, kNone for the file
    const auto& given = provided(kEverywhere);
    for (const auto file : files) {
        for (const auto p : given.of(file)) {
            at_.ws_.candidates_examined.step();
            if (in_class(p)) {
                asked.emplace(defs.parent[p.def], handed_as(p));
            } else if (of_module(p)) {
                names.insert(handed_as(p));
            }
        }
        const auto bring = [&](std::string_view name) {
            for (const auto p : imported(file, given, name)) {
                names.insert(handed_as(p));
            }
        };
        if (!at_.rec(file).wildcard_imports.empty()) {
            for (const auto name : given.names) {
                bring(name);
            }
            continue;
        }
        const auto& facts = at_.rec(file).surface();
        for (const auto bound : facts.imports.bound_names) {
            if (const auto name = facts.str(bound); given.names.contains(name)) {
                bring(name);
            }
        }
    }
    // The nearest one of a name is the one that runs, whether or not it says so itself: that is
    // how a directory switches one off. And of a class, its own.
    for (const auto name : names) {
        asked.emplace(extract::kNone, name);
        for (const auto p : provided(name).of(at_.file_)) {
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
