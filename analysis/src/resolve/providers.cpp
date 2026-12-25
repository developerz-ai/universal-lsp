// What a test framework hands a test by name: pytest runs the fixture `store` for `def
// test_total(store)` and passes what it gives. The plugin says which functions those are
// (`@provider`), what names one (`@reference.provided`) and which files' are handed to every
// file below them (`extraction.provider_files`).
#include "providers.hpp"

#include "paths.hpp"
#include "records.hpp"
#include "synthesize.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using graph::EdgeKind;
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

std::vector<SymRef> Providers::of(FileId file, std::string_view name,
                                  std::span<const SymRef> providers, std::uint32_t asking) {
    std::vector<SymRef> out;
    const SymRef self{at_.file_, asking};
    for (const auto p : providers) {
        at_.ws_.candidates_examined.step();
        if (p.file == file && p != self &&
            at_.rec(file).surface().defs.parent[p.def] == extract::kNone) {
            out.push_back(p);
        }
    }
    if (!out.empty()) {
        return out;
    }
    // `from shop.fixtures import store` makes it the module's.
    for (const auto handed : at_.in_exports(std::span(&file, 1), name, RefContext::call).targets) {
        if (handed != self && std::ranges::find(providers, handed) != providers.end()) {
            out.push_back(handed);
        }
    }
    return out;
}

Outcome Providers::handed(std::string_view name, std::uint32_t enclosing) {
    const auto all = at_.ws_.names.providers(at_.self_.family, at_.consult(name));
    if (all.empty()) {
        return Outcome::park(); // the framework's own, or a plugin's
    }
    const auto& defs = at_.facts_.defs;
    for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
        if (!extract::names_type(defs.kind[p])) {
            continue;
        }
        std::vector<SymRef> found;
        for (const auto m : at_.member_of({at_.file_, p}, name, RefContext::call, 0)) {
            if (m != SymRef{at_.file_, enclosing} && std::ranges::find(all, m) != all.end()) {
                found.push_back(m);
            }
        }
        if (!found.empty()) {
            return Outcome::of(std::move(found), Provenance::resolved);
        }
    }
    auto files = shared_files();
    files.insert(files.begin(), at_.file_);
    for (const auto file : files) {
        if (auto found = of(file, name, all, enclosing); !found.empty()) {
            return Outcome::of(std::move(found), Provenance::resolved);
        }
    }
    // One no import here shows: a plugin's, which a setting or a package's metadata loads. What
    // stands beside tests, or in another directory's file for its own, is handed to nobody here.
    std::vector<SymRef> maybe;
    const auto& shared = rules_of(at_.ws_, at_.self_.language).provider_files;
    for (const auto p : all) {
        const auto& tests = at_.rec(p.file).surface().tests.kind;
        if (p.file != at_.file_ &&
            std::ranges::find(tests, extract::TestKind::test) == tests.end() &&
            std::ranges::find(shared, paths::basename(at_.ws_.files.path(p.file))) ==
                shared.end()) {
            maybe.push_back(p);
        }
    }
    auto o = Outcome::of(std::move(maybe), Provenance::heuristic);
    o.demote();
    return o.kind == Outcome::Kind::none ? Outcome::park() : o;
}

std::vector<std::pair<std::uint32_t, SymRef>> Providers::to_all() {
    std::vector<std::pair<std::uint32_t, SymRef>> out;
    if (rules_of(at_.ws_, at_.self_.language).provider_files.empty()) {
        return out; // no framework of the language hands anything
    }
    const auto all = at_.ws_.names.providers(at_.self_.family, at_.consult(kEverywhere));
    const auto files = shared_files();
    for (const auto p : all) {
        at_.ws_.candidates_examined.step();
        const auto& defs = at_.rec(p.file).surface().defs;
        if (p.file == at_.file_) {
            out.emplace_back(defs.parent[p.def], p);
            continue;
        }
        const auto name = at_.rec(p.file).surface().str(defs.name[p.def]);
        if (defs.parent[p.def] == extract::kNone && std::ranges::any_of(files, [&](FileId file) {
                return !of(file, name, std::span(&p, 1), extract::kNone).empty();
            })) {
            out.emplace_back(extract::kNone, p);
        }
    }
    return out;
}

void synthesize_provided(const extract::FileFacts& facts, Lookup& lookup,
                         std::vector<ResolvedEdge>& out) {
    if (std::ranges::find(facts.tests.kind, extract::TestKind::test) == facts.tests.kind.end()) {
        return;
    }
    for (const auto& [from, to] : Providers(lookup).to_all()) {
        out.push_back({.from_def = from,
                       .to = to,
                       .kind = EdgeKind::calls,
                       .provenance = Provenance::resolved,
                       .candidates = 0});
    }
}

} // namespace ulsp::analysis::resolve
