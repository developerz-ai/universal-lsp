#include "engine/index/symbol_diff.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "index/name_subject.hpp"
#include "index/named_files.hpp"

#include <algorithm>
#include <map>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;

std::uint32_t line_of(const SymbolDelta& d) {
    // One of the two always exists: a delta with neither is never made.
    return d.after.value_or(d.before.value_or(SymbolState{})).line;
}

void sort_deltas(std::vector<SymbolDelta>& deltas) {
    std::sort(deltas.begin(), deltas.end(), [](const SymbolDelta& a, const SymbolDelta& b) {
        return std::tuple(a.path, line_of(a), a.key) < std::tuple(b.path, line_of(b), b.key);
    });
}

/// Every live row of `file` in `snap`, by canonical key.
std::map<std::string, Row> rows_by_key(const IndexSnapshot& snap, std::uint32_t file) {
    std::map<std::string, Row> out;
    const auto& t = snap.symbols();
    for (const Row r : snap.rows_of_file(file)) {
        if (t.live(r)) {
            out.emplace(t.key(r).canonical(), r);
        }
    }
    return out;
}

using LocalExports = std::unordered_set<std::string_view>;

LocalExports local_exports(const IndexSnapshot& snap, std::optional<std::uint32_t> file) {
    LocalExports out;
    if (file && is_script(snap.files()[*file]->language())) {
        const auto& facts = snap.files()[*file]->extracted->surface();
        const auto& aliases = *facts.namespace_aliases;
        // A source-less export clause records its local binding as the alias target.
        for (std::size_t i = 0; i < aliases.target.size(); ++i) {
            if (aliases.scope_kind[i] == analysis::extract::CppScope::file &&
                facts.quoted_at(aliases.statement[i].begin) == analysis::extract::kNone) {
                out.insert(facts.str(aliases.target[i]));
            }
        }
    }
    return out;
}

// The hashes are the file's digests: the cache holds them once, with its
// facts, and only the files a diff compares are decoded for them.
SymbolState state(const IndexSnapshot& snap, Row r, const LocalExports& exports) {
    const auto& extracted = *snap.files()[snap.row_file(r)]->extracted;
    const auto def = snap.row_def(r);
    const DefDigest& digest = extracted.digests().at(def);
    const auto& facts = extracted.surface();
    const auto& defs = facts.defs;
    using namespace analysis::extract;
    const bool local_export = !exports.empty() && exports.contains(facts.str(defs.name[def])) &&
                              defs.parent[def] == kNone && !of_a_block(facts, def) &&
                              given_alone(facts, def).empty() &&
                              facts.quoted_at(defs.name_range[def].bytes.begin) == kNone;
    const bool exported = (defs.modifiers[def] & modifier::exported) != 0 || local_export;
    return {digest.signature, digest.body, snap.symbols().start_line[r] + 1, digest.shape,
            exported};
}

SymbolDelta describe(const IndexSnapshot& snap, Row r, const std::string& key) {
    const auto& t = snap.symbols();
    return {key,
            std::string(t.path(r)),
            std::string(t.qualified_name(r)),
            std::string(analysis::graph::to_string(t.kind[r])),
            std::nullopt,
            std::nullopt};
}

/// Appends the deltas of one file present in either version (index or nullopt).
void diff_file(const IndexSnapshot& before, std::optional<std::uint32_t> old_file,
               const IndexSnapshot& after, std::optional<std::uint32_t> new_file, Moves moves,
               std::vector<SymbolDelta>& out) {
    const auto old_rows = old_file ? rows_by_key(before, *old_file) : std::map<std::string, Row>{};
    const auto new_rows = new_file ? rows_by_key(after, *new_file) : std::map<std::string, Row>{};
    const auto old_exports = local_exports(before, old_file);
    const auto new_exports = local_exports(after, new_file);
    for (const auto& [key, row] : old_rows) {
        const auto it = new_rows.find(key);
        SymbolDelta d = describe(it == new_rows.end() ? before : after,
                                 it == new_rows.end() ? row : it->second, key);
        d.before = state(before, row, old_exports);
        if (it != new_rows.end()) {
            d.after = state(after, it->second, new_exports);
        }
        const bool moved = d.after && d.before->line != d.after->line;
        if (d.change() || (moves == Moves::keep && moved)) {
            out.push_back(std::move(d));
        }
    }
    for (const auto& [key, row] : new_rows) {
        if (!old_rows.contains(key)) {
            SymbolDelta d = describe(after, row, key);
            d.after = state(after, row, new_exports);
            out.push_back(std::move(d));
        }
    }
}

} // namespace

std::string_view to_string(SymbolChangeKind kind) noexcept {
    switch (kind) {
    case SymbolChangeKind::added:
        return "added";
    case SymbolChangeKind::removed:
        return "removed";
    case SymbolChangeKind::signature:
        return "signature";
    case SymbolChangeKind::body:
        return "body";
    }
    return "body";
}

std::optional<SymbolChangeKind> SymbolDelta::change() const {
    if (!before && !after) {
        return std::nullopt;
    }
    if (!before) {
        return SymbolChangeKind::added;
    }
    if (!after) {
        return SymbolChangeKind::removed;
    }
    if (before->signature != after->signature || before->exported != after->exported) {
        return SymbolChangeKind::signature;
    }
    if (before->body != after->body) {
        return SymbolChangeKind::body;
    }
    return std::nullopt;
}

std::vector<FileChange> changed_files(const IndexSnapshot& before, const IndexSnapshot& after) {
    const auto& old = before.files();
    const auto& now = after.files();
    std::vector<FileChange> out;
    std::uint32_t b = 0;
    std::uint32_t a = 0;
    while (b < old.size() || a < now.size()) {
        if (b < old.size() && a < now.size() && old[b] == now[a]) {
            ++b;
            ++a;
            continue;
        }
        const int order = b == old.size()   ? 1
                          : a == now.size() ? -1
                                            : old[b]->path.compare(now[a]->path);
        if (order < 0) {
            out.push_back({b++, std::nullopt});
        } else if (order > 0) {
            out.push_back({std::nullopt, a++});
        } else {
            if (old[b]->content != now[a]->content) {
                out.push_back({b, a});
            }
            ++b;
            ++a;
        }
    }
    return out;
}

std::vector<SymbolDelta> symbol_diff(const IndexSnapshot& before, const IndexSnapshot& after,
                                     Moves moves) {
    std::vector<SymbolDelta> out;
    for (const FileChange& file : changed_files(before, after)) {
        diff_file(before, file.before, after, file.after, moves, out);
    }
    sort_deltas(out);
    return out;
}

std::vector<SymbolDelta> compose(std::vector<SymbolDelta> earlier,
                                 const std::vector<SymbolDelta>& later) {
    std::map<std::string, SymbolDelta> by_key;
    for (auto& d : earlier) {
        by_key.emplace(d.key, std::move(d));
    }
    for (const auto& d : later) {
        const auto [it, inserted] = by_key.emplace(d.key, d);
        if (!inserted) {
            auto before = it->second.before;
            it->second = d;
            it->second.before = before;
        }
    }
    std::vector<SymbolDelta> out;
    for (auto& [key, d] : by_key) {
        // Dropped only when nothing differs at all; a move stays, so a later
        // composition still knows where the definition went.
        if (d.before != d.after) {
            out.push_back(std::move(d));
        }
    }
    sort_deltas(out);
    return out;
}

std::vector<MovedPair> pair_moves(const std::vector<SymbolDelta>& deltas) {
    struct Key {
        std::string_view kind;
        std::uint64_t hash = 0;

        bool operator==(const Key&) const = default;
    };

    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            return std::hash<std::string_view>{}(k.kind) ^ (k.hash * 0x9E3779B97F4A7C15ULL);
        }
    };

    // How many removed and added definitions have the hash, and the first of
    // each: all a 1:1 match needs.
    struct Side {
        std::size_t count = 0;
        std::size_t first = 0;

        void add(std::size_t i) {
            if (count++ == 0) {
                first = i;
            }
        }
    };

    struct Sides {
        Side removed;
        Side added;

        bool one_to_one() const { return removed.count == 1 && added.count == 1; }
    };

    using Join = std::unordered_map<Key, Sides, KeyHash>;

    Join by_text(2 * deltas.size());
    Join by_shape(2 * deltas.size());
    for (std::size_t i = 0; i < deltas.size(); ++i) {
        const auto& d = deltas[i];
        const auto change = d.change();
        // change() is removed only with a before and added only with an after;
        // the optionals are checked again so that is not taken on trust.
        if (change == SymbolChangeKind::removed && d.before.has_value()) {
            by_text[{d.kind, d.before->body}].removed.add(i);
            if (d.before->shape != 0) {
                by_shape[{d.kind, d.before->shape}].removed.add(i);
            }
        } else if (change == SymbolChangeKind::added && d.after.has_value()) {
            by_text[{d.kind, d.after->body}].added.add(i);
            if (d.after->shape != 0) {
                by_shape[{d.kind, d.after->shape}].added.add(i);
            }
        }
    }
    std::vector<MovedPair> out;
    std::vector<bool> paired(deltas.size(), false);
    for (const auto& [text, sides] : by_text) {
        if (sides.one_to_one()) {
            out.push_back({sides.removed.first, sides.added.first, false});
            paired[sides.removed.first] = true;
            paired[sides.added.first] = true;
        }
    }
    for (const auto& [shape, sides] : by_shape) {
        // By the same name only what stands before it is another: it was moved and changed.
        if (sides.one_to_one() && !paired[sides.removed.first] && !paired[sides.added.first] &&
            last_part(deltas[sides.removed.first].name) !=
                last_part(deltas[sides.added.first].name)) {
            out.push_back({sides.removed.first, sides.added.first, true});
        }
    }
    std::ranges::sort(out, {}, &MovedPair::added);
    return out;
}

} // namespace ulsp::indexer
