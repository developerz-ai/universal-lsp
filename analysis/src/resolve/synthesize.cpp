#include "synthesize.hpp"

#include "analysis/index/symbol_table.hpp"
#include "paths.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::resolve {
namespace {

using graph::EdgeKind;
using graph::Provenance;

bool upper(char c) {
    return c >= 'A' && c <= 'Z';
}

// `test_load` -> load; `TestDescribe` -> Describe, describe; `testLoad` -> Load, load.
std::vector<std::string> subject_names(std::string_view name) {
    std::string_view core = name;
    for (const std::string_view prefix : {"test_", "Test", "test"}) {
        if (core.size() > prefix.size() && core.starts_with(prefix)) {
            core.remove_prefix(prefix.size());
            break;
        }
    }
    for (const std::string_view suffix : {"_test", "Test"}) {
        if (core.size() > suffix.size() && core.ends_with(suffix)) {
            core.remove_suffix(suffix.size());
            break;
        }
    }
    if (core == name || core.empty()) {
        return {};
    }
    std::vector<std::string> out{std::string(core)};
    if (upper(core.front())) {
        std::string lower(core);
        lower.front() = static_cast<char>(lower.front() - 'A' + 'a');
        out.push_back(std::move(lower));
    }
    return out;
}

constexpr std::array kJsExtensions{std::string_view{".ts"}, std::string_view{".tsx"},
                                   std::string_view{".js"}, std::string_view{".jsx"}};

std::optional<FileId> subject_file(const Workspace& ws, FileId test, std::string_view base) {
    const auto& r = ws.records[test];
    std::vector<FileId> candidates;
    auto collect = [&](std::string_view b) {
        for (const auto id : ws.files.by_basename(b)) {
            if (id != test && ws.records[id].live) {
                candidates.push_back(id);
            }
        }
    };
    collect(base);
    if (r.family == ws.strings.find("javascript")) { // tsx and typescript too (receivers.family)
        for (const auto ext : kJsExtensions) {
            const auto alt = std::string(paths::without_extension(base)) + std::string(ext);
            if (alt != base) {
                collect(alt);
            }
        }
    }
    if (candidates.empty()) {
        return std::nullopt;
    }
    for (const auto& imp : r.imports) {
        for (const auto t : imp.targets) {
            if (std::ranges::find(candidates, t) != candidates.end()) {
                return t;
            }
        }
    }
    const auto dir = paths::dirname(ws.files.path(test));
    for (const auto c : candidates) {
        if (paths::dirname(ws.files.path(c)) == dir) {
            return c;
        }
    }
    if (candidates.size() == 1) {
        return candidates.front();
    }
    return std::nullopt; // several same-named files, none imported: no guess
}

} // namespace

std::optional<std::string> subject_base(std::string_view test_base) {
    const auto ext = paths::extension(test_base);
    std::string_view stem = paths::without_extension(test_base);
    for (const std::string_view suffix : {".test", ".spec", "_test", "_spec", "Tests", "Test"}) {
        if (stem.size() > suffix.size() && stem.ends_with(suffix)) {
            return std::string(stem.substr(0, stem.size() - suffix.size())) + std::string(ext);
        }
    }
    if (stem.size() > 5 && stem.starts_with("test_")) {
        return std::string(stem.substr(5)) + std::string(ext);
    }
    return std::nullopt;
}

void synthesize_tests(Workspace& ws, FileId file, Lookup& lookup, std::vector<ResolvedEdge>& out) {
    const auto& r = ws.records[file];
    const auto base = subject_base(paths::basename(ws.files.path(file)));
    if (base) {
        if (const auto subject = subject_file(ws, file, *base)) {
            out.push_back({.from_def = extract::kNone,
                           .to = {*subject, extract::kNone},
                           .kind = EdgeKind::tests,
                           .provenance = Provenance::synthesized,
                           .candidates = 0});
        }
    }
    const auto& tests = r.surface().tests;
    const bool test_file =
        (index::path_flags(ws.files.path(file)) & index::symbol_flags::test) != 0;
    for (std::uint32_t t = 0; t < tests.size(); ++t) {
        const auto def = tests.def[t];
        if (def == extract::kNone || tests.kind[t] == extract::TestKind::suite ||
            extract::provides(tests.kind[t]) || tests.kind[t] == extract::TestKind::titled ||
            (tests.kind[t] == extract::TestKind::named && !test_file)) {
            continue;
        }
        for (const auto& name : subject_names(r.surface().str(r.surface().defs.name[def]))) {
            auto o = lookup.by_name(name, extract::RefContext::call, def);
            if (o.certain() && o.targets.front() != SymRef{file, def}) {
                out.push_back({.from_def = def,
                               .to = o.targets.front(),
                               .kind = EdgeKind::tests,
                               .provenance = Provenance::synthesized,
                               .candidates = 0});
                break;
            }
        }
    }
}

} // namespace ulsp::analysis::resolve
