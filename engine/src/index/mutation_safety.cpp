#include "index/mutation_safety.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_text.hpp"

#include <unordered_set>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;

bool stopped(const NameScan& scan) {
    return scan.stop.stop_requested() || (scan.expired && scan.expired());
}

bool same_package(const MutationDefinition& from, const analysis::extract::FileFacts& facts,
                  std::string_view path) {
    return from.facts.package == facts.package && core::path_from_utf8(from.path).parent_path() ==
                                                      core::path_from_utf8(path).parent_path();
}

std::optional<MutationBlocker> go_destination(const IndexSnapshot& snap, Row row,
                                              const MutationDefinition& from,
                                              std::string_view destination, const NameScan& scan) {
    using analysis::extract::kNone;
    const auto& t = snap.symbols();
    if (from.facts.defs.parent[from.def] == kNone && destination != "_") {
        for (const auto candidate : snap.exact(destination)) {
            if (candidate == row) {
                continue;
            }
            const auto& rec = *snap.files()[snap.row_file(candidate)];
            if (rec.language() != "go") {
                continue;
            }
            const auto& facts = rec.extracted->facts();
            if (facts.defs.parent[snap.row_def(candidate)] == kNone &&
                same_package(from, facts, rec.path)) {
                return MutationBlocker{"destination already declared in the Go package", rec.path,
                                       facts.defs.name_range[snap.row_def(candidate)].start_line +
                                           1};
            }
        }
    }
    const auto exported = [](std::string_view name) {
        return !name.empty() && name.front() >= 'A' && name.front() <= 'Z';
    };
    if (exported(t.name(row)) && !exported(destination)) {
        for (const auto& site : settled_sites(snap, snap.row_node(row), scan)) {
            const auto& rec = *snap.files()[site.file];
            if (rec.language() == "go" && !same_package(from, rec.extracted->facts(), rec.path)) {
                return MutationBlocker{"destination would hide a Go export", rec.path,
                                       site.line + 1};
            }
        }
    }
    return std::nullopt;
}

std::optional<MutationBlocker> check_definition(const IndexSnapshot& snap, Row row,
                                                std::optional<std::string_view> destination,
                                                const NameScan& scan) {
    const auto& rec = *snap.files()[snap.row_file(row)];
    const auto def = snap.row_def(row);
    const auto& indexed = rec.extracted->facts();
    const auto* language = snap.languages().find(indexed.language);
    if (stopped(scan)) {
        return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
    }
    const FileText text(scan, rec.path);
    if (!text.present()) {
        return MutationBlocker{"mutation evidence could not be read", rec.path, 1};
    }
    if (!language) {
        return std::nullopt;
    }
    std::optional<analysis::extract::FileFacts> updated;
    auto live_def = def;
    if (core::hash128(text.view()) != rec.content) {
        if (!scan.buffer) {
            return MutationBlocker{"definition changed since it was indexed", rec.path, 1};
        }
        auto fresh = analysis::extract::extract_file_facts(
            *language, text.view(), {.registry = &snap.languages(), .stop = scan.stop, .skip = {}});
        if (!fresh) {
            return MutationBlocker{"current definition could not be checked", rec.path, 1};
        }
        updated.emplace(std::move(fresh.value()));
        const auto& was = indexed.defs;
        const auto& now = updated->defs;
        const auto target = indexed.str(was.qualified_name[def]);
        for (live_def = 0; live_def < now.size(); ++live_def) {
            if (updated->str(now.qualified_name[live_def]) == target &&
                now.kind[live_def] == was.kind[def] && now.ordinal[live_def] == was.ordinal[def]) {
                break;
            }
        }
        if (live_def == now.size()) {
            return MutationBlocker{"current definition no longer matches the index", rec.path, 1};
        }
    }
    const MutationDefinition from{updated ? *updated : indexed, live_def, rec.path, text.view()};
    if (auto reason = mutation_hook(*language, from, destination)) {
        return reason;
    }
    if (destination && from.facts.language == "go") {
        if (auto reason = go_destination(snap, row, from, *destination, scan)) {
            return reason;
        }
    }
    if (auto reason = mutation_uses(snap, from, scan)) {
        return reason;
    }
    if (stopped(scan)) {
        return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
    }
    return std::nullopt;
}

} // namespace

std::string MutationBlocker::message() const {
    return reason + " at " + path + ':' + std::to_string(line);
}

std::optional<MutationBlocker> mutation_blocker(const IndexSnapshot& snap, analysis::index::Row row,
                                                std::optional<std::string_view> destination,
                                                const NameScan& scan,
                                                std::span<const std::uint32_t> family) {
    if (auto reason = check_definition(snap, row, destination, scan)) {
        return reason;
    }
    std::unordered_set<Row> checked{row};
    for (const auto node : family) {
        for (const auto part : snap.graph().entity(node)) {
            const auto other = snap.graph().ref(part).row;
            if (other != analysis::index::SymbolTable::kNoRow && checked.insert(other).second) {
                if (auto reason = check_definition(snap, other, destination, scan)) {
                    return reason;
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
