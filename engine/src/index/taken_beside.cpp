#include "index/taken_beside.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "index/name_subject.hpp"
#include "index/seen_packages.hpp"
#include "index/side_by_side.hpp"
#include "index/type_scopes.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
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

/// A type is known by its whole name in all of a program.
bool shares_types(std::string_view language) {
    constexpr std::array<std::string_view, 8> those{"ruby",   "elixir", "php",    "java",
                                                    "kotlin", "scala",  "csharp", "swift"};
    return one_of(language, those);
}

/// Whether two of one parent are in one scope for certain. An object of a script is no
/// definition, and `[{ load() {} }, { fetch() {} }]` are two; nor is a group of examples of
/// Ruby.
bool one_scope(const analysis::extract::FileFacts& facts, std::uint32_t a, std::uint32_t b) {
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

class Beside {
public:
    Beside(const IndexSnapshot& snap, std::string_view name)
        : snap_(snap), t_(snap.symbols()), name_(name), scopes_(snap) {}

    /// Adds `row`, one that is renamed.
    void rename(Row row) {
        for (const auto node : extended_by(row)) {
            extensions_.try_emplace(node, row);
        }
        const Row type = type_that_has(row);
        if (type == SymbolTable::kNoRow) {
            free_.push_back(row);
            return;
        }
        const auto node = canonical(type);
        if (own_.try_emplace(node, row).second && (!own_alone(row) || t_.language(row) == "cpp")) {
            for (const auto& [base, proven] : scopes_.above(node)) {
                auto& known = above_.try_emplace(base, row, proven).first->second;
                known.first = own_alone(known.first) ? row : known.first;
                known.second = known.second || proven;
            }
        }
    }

    /// Where `other` stands to those, by its name one of them from then on.
    std::optional<TakenBeside> look(Row other) {
        for (const auto node : extended_by(other)) {
            if (const auto member = beside_extension(node, other, true)) {
                return member;
            }
        }
        const Row type = type_that_has(other);
        if (type == SymbolTable::kNoRow) {
            return look_outside(other);
        }
        const auto node = canonical(type);
        if (const auto extension = beside_extension(node, other, false)) {
            return extension;
        }
        if (const auto own = own_.find(node); own != own_.end()) {
            return judged(own->second, other, Where::there, true);
        }
        // C++ looks for the name before it asks who may use it: a private one below hides this too.
        if (const auto base = above_.find(node);
            base != above_.end() &&
            (is_virtual(other) || (!own_alone(other) && (!own_alone(base->second.first) ||
                                                         t_.language(other) == "cpp")))) {
            return judged(base->second.first, other, Where::above, base->second.second);
        }
        // A private one below hides it all the same, or is taken for one that overrides it.
        std::optional<TakenBeside> out;
        for (const auto& [base, proven] : scopes_.above(node)) {
            const auto own = own_.find(base);
            if (own != own_.end() && (is_virtual(own->second) || !own_alone(own->second)) &&
                (!out || proven)) {
                out = judged(own->second, other, Where::below, proven);
            }
        }
        return out;
    }

private:
    /// The type that has `row` as a member; none has Kotlin's `fun Till.load()` at the top of a
    /// file.
    Row type_that_has(Row row) const {
        return !extended_by(row).empty() && t_.parent[row] == SymbolTable::kNoRow
                   ? SymbolTable::kNoRow
                   : type_of_member(snap_, row);
    }

    /// The types that extension `row` is written for: those of the name that it has of its
    /// receiver, where a member of one always wins. None for any other.
    std::vector<std::uint32_t> extended_by(Row row) const {
        constexpr std::array<std::string_view, 2> those{"kotlin", "csharp"};
        const auto of = defined(row);
        const auto called = of.facts->receiver_of(of.def);
        std::vector<std::uint32_t> out;
        if (called.empty() || !one_of(t_.language(row), those) ||
            (of.facts->defs.modifiers[of.def] & analysis::extract::modifier::receiver) == 0) {
            return out;
        }
        for (const Row type : snap_.exact(called)) {
            if (t_.name(type) == called && snap_.row_node(type) != kNoIndex &&
                analysis::graph::names_type(t_.kind[type]) &&
                speech(t_.language(type)) == speech(t_.language(row))) {
                out.push_back(canonical(type));
            }
        }
        return out;
    }

    /// Whether one of two types is the other or built on it, and whether that is proven; nothing
    /// where they are not related.
    std::optional<bool> related(std::uint32_t one, std::uint32_t other) {
        if (one == other) {
            return true;
        }
        for (const auto& [below, above] : {std::pair(one, other), std::pair(other, one)}) {
            const auto& bases = scopes_.above(below);
            if (const auto base = bases.find(above); base != bases.end()) {
                return base->second;
            }
        }
        return std::nullopt;
    }

    /// `other`, which is an extension of type `node` or a member of it, beside the one of the other
    /// kind that is renamed, of that type or a related one.
    std::optional<TakenBeside> beside_extension(std::uint32_t node, Row other, bool extends) {
        std::optional<TakenBeside> out;
        for (const auto& [type, row] : extends ? own_ : extensions_) {
            const Row member = extends ? row : other;
            const Row extension = extends ? other : row;
            const auto of = defined(member);
            const auto proven = related(type, node);
            if (!proven || of.facts->defs.visibility[of.def] ==
                               analysis::extract::Visibility::private_) { // not to its callers
                continue;
            }
            const auto side = beside_a_member(defined(extension), of);
            const bool one =
                *proven && side == SideBySide::hidden && extended_by(extension).size() == 1;
            if (side != SideBySide::apart && (!out || (one && !out->one))) {
                out = TakenBeside{.row = other, .one = one};
            }
        }
        return out;
    }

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
        const auto sees = [&](Row from, Row of) {
            return seen_in_package(t_.path(from), t_.path(of), language, snap_.languages()) ==
                   InPackage::seen;
        };
        if (shares_packages(language) && (sees(row, other) || sees(other, row))) {
            return true;
        }
        return shares_types(language) &&
                       analysis::extract::owns_members(one.facts->defs.kind[one.def]) &&
                       analysis::extract::owns_members(two.facts->defs.kind[two.def])
                   ? std::optional(false)
                   : std::nullopt;
    }

    /// No type that is built on its own has it by the new name: a private one of Java, Python's
    /// `__load`, but for that of a class called by underscores alone, which mangles none.
    bool own_alone(Row row) const {
        constexpr std::array<std::string_view, 4> also{"php", "cpp", "swift", "scala"};
        const auto language = t_.language(row);
        const auto of = defined(row);
        const auto& defs = of.facts->defs;
        const auto parent = defs.parent[of.def];
        const bool mangles =
            parent != analysis::extract::kNone &&
            of.facts->str(defs.name[parent]).find_first_not_of('_') != std::string_view::npos;
        return (language == "python" && mangles && name_.starts_with("__") &&
                !name_.ends_with("__")) ||
               (defs.visibility[of.def] == analysis::extract::Visibility::private_ &&
                (enforces_private(language) || one_of(language, also)));
    }

    /// C++: what a class below has of its name and arguments overrides it, whoever may call either.
    bool is_virtual(Row row) const {
        namespace modifier = analysis::extract::modifier;
        const auto of = defined(row);
        constexpr auto any = modifier::virtual_ | modifier::override_ | modifier::final_;
        return t_.language(row) == "cpp" && (of.facts->defs.modifiers[of.def] & any) != 0;
    }

    const IndexSnapshot& snap_;
    const SymbolTable& t_;
    std::string_view name_;
    TypeScopes scopes_;
    std::map<std::uint32_t, Row> own_;        // by the type that has it
    std::map<std::uint32_t, Row> extensions_; // by the type each is written for
    /// By a type that one of those is built on, and whether that is proven.
    std::map<std::uint32_t, std::pair<Row, bool>> above_;
    std::vector<Row> free_; // in no type
};

} // namespace

bool hidden_in_one_scope(const analysis::extract::FileFacts& facts, std::uint32_t a,
                         std::uint32_t b) {
    const auto& defs = facts.defs;
    const auto before = [&](std::uint32_t def) { // `shop.` of `shop.load`
        const auto whole = facts.str(defs.qualified_name[def]);
        return whole.substr(0, whole.size() -
                                   std::min<std::size_t>(whole.size(), defs.name[def].length));
    };
    return defs.parent[a] == defs.parent[b] && before(a) == before(b) &&
           analysis::extract::seen_within(facts, a) == analysis::extract::seen_within(facts, b) &&
           one_scope(facts, a, b) && side_by_side({&facts, a}, {&facts, b}) == SideBySide::hidden;
}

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
    Beside beside(snap, name);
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
