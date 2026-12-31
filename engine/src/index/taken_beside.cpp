#include "index/taken_beside.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "index/base_names.hpp"
#include "index/name_subject.hpp"
#include "index/side_by_side.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;
using analysis::index::SymbolTable;
using Where = TakenBeside::Where;

template <std::size_t N>
bool one_of(std::string_view language, const std::array<std::string_view, N>& languages) {
    return std::ranges::find(languages, language) != languages.end();
}

/// What a file of a directory has at its top, every other one of its package there sees.
bool shares_packages(std::string_view language) {
    constexpr std::array<std::string_view, 5> those{"go", "java", "kotlin", "scala", "csharp"};
    return one_of(language, those);
}

/// A type is known by its whole name in all of a program.
bool shares_types(std::string_view language) {
    constexpr std::array<std::string_view, 8> those{"ruby",   "elixir", "php",    "java",
                                                    "kotlin", "scala",  "csharp", "swift"};
    return one_of(language, those);
}

std::string_view directory_of(std::string_view path) {
    return path.substr(0, path.rfind('/') + 1); // npos + 1 is 0
}

class Beside {
public:
    explicit Beside(const IndexSnapshot& snap) : snap_(snap), t_(snap.symbols()) {}

    /// Adds `row`, one that is renamed.
    void rename(Row row) {
        const Row type = type_of_member(snap_, row);
        if (type == SymbolTable::kNoRow) {
            free_.push_back(row);
            return;
        }
        const auto node = canonical(type);
        if (own_.try_emplace(node, row).second && !own_alone(row)) {
            for (const auto& [base, proven] : above(node)) {
                auto& known = above_.try_emplace(base, row, proven).first->second;
                known.second = known.second || proven;
            }
        }
    }

    /// Where `other` stands to those, by its name one of them from then on.
    std::optional<TakenBeside> look(Row other) const {
        const Row type = type_of_member(snap_, other);
        if (type == SymbolTable::kNoRow) {
            return look_outside(other);
        }
        const auto node = canonical(type);
        if (const auto own = own_.find(node); own != own_.end()) {
            return judged(own->second, other, Where::there, true);
        }
        if (own_alone(other)) {
            return std::nullopt;
        }
        if (const auto base = above_.find(node); base != above_.end()) {
            return judged(base->second.first, other, Where::above, base->second.second);
        }
        std::optional<TakenBeside> out;
        for (const auto& [base, proven] : above(node)) {
            const auto own = own_.find(base);
            if (own != own_.end() && !own_alone(own->second) && (!out || proven)) {
                out = judged(own->second, other, Where::below, proven);
            }
        }
        return out;
    }

private:
    std::uint32_t canonical(Row row) const { return snap_.graph().canonical(snap_.row_node(row)); }

    DefinedIn defined(Row row) const {
        return {&snap_.files()[snap_.row_file(row)]->extracted->surface(), snap_.row_def(row)};
    }

    /// Nothing where the language tells the two apart.
    std::optional<TakenBeside> judged(Row row, Row other, Where where, bool together) const {
        if (speech(t_.language(row)) != speech(t_.language(other))) {
            return std::nullopt;
        }
        const auto side = side_by_side(defined(row), defined(other));
        return side == SideBySide::apart
                   ? std::nullopt
                   : std::optional(
                         TakenBeside{other, where, together && side == SideBySide::hidden});
    }

    /// Of one that is in no type: the surest.
    std::optional<TakenBeside> look_outside(Row other) const {
        std::optional<TakenBeside> out;
        for (const Row row : free_) {
            const auto together = seen_together(row, other);
            const auto one = together ? judged(row, other, Where::there, *together) : std::nullopt;
            if (one && (!out || (one->one && !out->one))) {
                out = one;
            }
        }
        return out;
    }

    /// Whether two of one parent are in one scope for certain. An object of a script is no
    /// definition, and `[{ load() {} }, { fetch() {} }]` are two; nor is a group of examples of
    /// Ruby.
    static bool one_scope(const analysis::extract::FileFacts& facts, std::uint32_t a,
                          std::uint32_t b) {
        const auto& defs = facts.defs;
        if (facts.language == "ruby") {
            const analysis::extract::BlockScopes blocks(facts);
            return blocks.at(defs.name_range[a].bytes.begin) ==
                   blocks.at(defs.name_range[b].bytes.begin);
        }
        const auto member = [&](std::uint32_t def) {
            return defs.kind[def] == analysis::extract::DefKind::method ||
                   defs.kind[def] == analysis::extract::DefKind::field;
        };
        const auto around = defs.parent[a];
        return !member(a) || !member(b) ||
               (around != analysis::extract::kNone &&
                analysis::extract::owns_members(defs.kind[around]));
    }

    /// Whether the same code sees both; false where only a program that has both files would.
    std::optional<bool> seen_together(Row row, Row other) const {
        const auto before = [&](Row of) { // `shop.` of `shop.load`
            const auto whole = t_.qualified_name(of);
            return whole.substr(0, whole.size() - std::min(whole.size(), t_.name(of).size()));
        };
        const auto one = defined(row);
        const auto two = defined(other);
        const auto seen = analysis::extract::seen_within(*one.facts, one.def);
        if (before(row) != before(other)) {
            return std::nullopt;
        }
        if (snap_.row_file(row) == snap_.row_file(other)) {
            return t_.parent[row] == t_.parent[other] &&
                           seen == analysis::extract::seen_within(*two.facts, two.def)
                       ? std::optional(one_scope(*one.facts, one.def, two.def))
                       : std::nullopt;
        }
        const auto language = t_.language(row);
        if (language != t_.language(other) || one.facts->package != two.facts->package ||
            !seen.empty() || !analysis::extract::seen_within(*two.facts, two.def).empty()) {
            return std::nullopt;
        }
        if (shares_packages(language) &&
            directory_of(t_.path(row)) == directory_of(t_.path(other))) {
            return true;
        }
        return shares_types(language) &&
                       analysis::extract::owns_members(one.facts->defs.kind[one.def]) &&
                       analysis::extract::owns_members(two.facts->defs.kind[two.def])
                   ? std::optional(false)
                   : std::nullopt;
    }

    /// No type that is built on its own has it: a private one of Java, Python's `__load`.
    bool own_alone(Row row) const {
        constexpr std::array<std::string_view, 4> also{"php", "cpp", "swift", "scala"};
        const auto language = t_.language(row);
        const auto name = t_.name(row);
        const auto of = defined(row);
        return (language == "python" && name.starts_with("__") && !name.ends_with("__")) ||
               (of.facts->defs.visibility[of.def] == analysis::extract::Visibility::private_ &&
                (enforces_private(language) || one_of(language, also)));
    }

    /// The types that `node` is built on, and whether it is proven to be; not where no more is
    /// known than what an alias or a name may stand for (BaseNames).
    std::map<std::uint32_t, bool> above(std::uint32_t node) const {
        using analysis::graph::EdgeKind;
        const auto& g = snap_.graph();
        std::map<std::uint32_t, bool> out;
        std::vector<std::uint32_t> open{node};
        const auto walk = [&](bool proven, const auto& bases_of) {
            constexpr std::size_t most = 64;
            while (!open.empty() && out.size() < most) {
                const auto at = open.back();
                open.pop_back();
                for (const auto base : bases_of(at)) {
                    const auto its = g.canonical(base);
                    if (its != node && out.try_emplace(its, proven).second) {
                        open.push_back(its);
                    }
                }
            }
        };
        walk(true, [&](std::uint32_t at) {
            std::vector<std::uint32_t> bases;
            for (const QueryEdge& e : g.entity_out(at)) {
                if (e.kind == EdgeKind::extends || e.kind == EdgeKind::implements) {
                    bases.push_back(e.node);
                }
            }
            return bases;
        });
        open.assign(1, node);
        std::ranges::transform(out, std::back_inserter(open),
                               [](const auto& b) { return b.first; });
        walk(false, [&](std::uint32_t at) { return snap_.base_names().of(snap_, at); });
        return out;
    }

    const IndexSnapshot& snap_;
    const SymbolTable& t_;
    std::map<std::uint32_t, Row> own_; // by the type that has it
    /// By a type that one of those is built on, and whether that is proven.
    std::map<std::uint32_t, std::pair<Row, bool>> above_;
    std::vector<Row> free_; // in no type
};

} // namespace

std::vector<TakenBeside> taken_beside(const IndexSnapshot& snap,
                                      std::span<const std::uint32_t> nodes, std::string_view name) {
    const auto& t = snap.symbols();
    std::vector<Row> named;
    std::ranges::copy_if(snap.exact(name), std::back_inserter(named), [&](Row row) {
        return t.name(row) == name && snap.row_node(row) != kNoIndex;
    });
    std::vector<TakenBeside> out;
    if (named.empty()) {
        return out;
    }
    Beside beside(snap);
    for (const auto node : nodes) {
        for (const auto twin : snap.graph().entity(node)) {
            beside.rename(snap.graph().ref(twin).row);
        }
    }
    std::ranges::sort(named);
    for (const Row other : named) {
        if (const auto found = beside.look(other)) {
            out.push_back(*found);
        }
    }
    return out;
}

} // namespace ulsp::indexer
