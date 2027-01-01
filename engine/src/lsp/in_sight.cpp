#include "lsp/in_sight.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/python_names.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "index/place_verdict.hpp"
#include "lsp/ends.hpp"
#include "lsp/imported.hpp"
#include "lsp/members.hpp"
#include "lsp/owners.hpp"
#include "lsp/receivers.hpp"
#include "lsp/told_apart.hpp"
#include "lsp/unsaved.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::name_byte;

/// A receiver that nobody can name: `make()` of `make().veer()`.
constexpr std::string_view kNameless = "?";

bool one_of(std::string_view word, const auto& words) {
    return std::ranges::find(words, word) != words.end();
}

/// The languages where a bare `veer()` in a class is never its method: that takes a `this.`.
bool members_by_receiver(std::string_view language) {
    constexpr std::array<std::string_view, 7> languages{"python", "go",  "rust", "php",
                                                        "objc",   "lua", "luau"};
    return script(language) || one_of(language, languages);
}

/// The module or the object itself, by a word that is no name of either.
bool itself(std::string_view word, std::string_view language) {
    constexpr std::array<std::string_view, 3> words{"__MODULE__", "?MODULE", "$self"};
    return own_word(word, language) || one_of(word, words);
}

/// `path` without its last name: `shop.Quay` of `shop.Quay.veer`.
std::string_view around(std::string_view path, std::string_view name) {
    path.remove_suffix(path.ends_with(name) ? name.size() : 0);
    return path.substr(0, path.find_last_not_of(".:\\#/") + 1); // npos + 1 is 0
}

/// The type, the module or the object that has `def`; "" for what the file has at its top.
std::string_view scope_of(const FileFacts& facts, std::uint32_t def) {
    const auto object = analysis::extract::given_to(facts, def); // `kit.open = () => 1`
    return !object.empty()
               ? object
               : around(facts.str(facts.defs.qualified_name[def]), facts.str(facts.defs.name[def]));
}

/// The one that the code in `def` is in. An `impl` of Rust and `void Quay::turn() {}` of C++ are in
/// no definition of it: the name says it.
std::string_view scope_at(const FileFacts& facts, std::uint32_t def) {
    for (; def != kNone; def = facts.defs.parent[def]) {
        if (analysis::extract::owns_members(facts.defs.kind[def])) {
            return facts.str(facts.defs.qualified_name[def]);
        }
        const auto scope = scope_of(facts, def);
        const auto parent = facts.defs.parent[def];
        const auto outer =
            parent == kNone ? std::string_view{} : facts.str(facts.defs.qualified_name[parent]);
        if (analysis::extract::is_member(facts, def) || scope != outer) {
            return scope;
        }
    }
    return {};
}

/// `super` in a path of Rust: the module around the one that `def` is in. nullopt: it is in none.
std::optional<std::string_view> module_around(const FileFacts& facts, std::uint32_t def) {
    for (; def != kNone; def = facts.defs.parent[def]) {
        if (facts.defs.kind[def] == analysis::extract::DefKind::module) {
            return scope_of(facts, def);
        }
    }
    return std::nullopt;
}

/// What stands in front of the word at `begin` that is no reference, where a member operator does:
/// its last name, or kNameless. nullopt for one that stands alone, as in `...veer`, `0..veer`,
/// Swift's `.veer`.
std::optional<std::string_view> in_front(std::string_view text, std::uint32_t begin) {
    constexpr std::array<std::string_view, 6> operators{"?->", "?.", "&.", "->", "::", "."};
    auto before = text.substr(0, begin);
    const auto op = std::ranges::find_if(
        operators, [&](std::string_view each) { return before.ends_with(each); });
    if (op == operators.end()) {
        return std::nullopt;
    }
    before.remove_suffix(op->size());
    const auto end = before.find_last_not_of(" \t\r\n") + 1; // npos + 1 is 0
    const auto gap = before.substr(end);
    before = before.substr(0, end);
    constexpr std::string_view kCloses = ")]}>\"'`!?";
    if (before.empty() || (!gap.empty() && gap.find('\n') == std::string_view::npos) ||
        (!name_byte(before.back()) && kCloses.find(before.back()) == std::string_view::npos)) {
        return std::nullopt;
    }
    auto start = before.size();
    while (start > 0 && (name_byte(before[start - 1]) || before[start - 1] == '$')) {
        --start;
    }
    const auto word = before.substr(start);
    constexpr std::string_view kLonger = ".:>";
    const bool longer = start > 0 && kLonger.find(before[start - 1]) != std::string_view::npos;
    return word.empty() || longer || !gap.empty() ? kNameless : word;
}

/// What the name at `cursor` is called on; nullopt for one that stands alone.
std::optional<std::string_view> called_on(const Asked& ask, const Cursor& cursor) {
    const FileFacts& facts = ask.facts;
    if (facts.language == "hcl") {
        return std::nullopt; // `var.region`: which kind of block it is, and no value
    }
    if (cursor.kind == Cursor::Kind::reference) {
        const auto on = facts.str(facts.refs.receiver[cursor.index]);
        return on.empty() ? std::nullopt : std::optional(on);
    }
    const bool sheet = facts.language == "css" || facts.language == "scss"; // `.veer {`
    return sheet ? std::nullopt : in_front(ask.view->text(), cursor.begin);
}

class Sight {
public:
    Sight(Asked& ask, const Cursor& cursor, std::string_view on)
        : ask_(ask), facts_(ask.facts), cursor_(cursor), on_(on) {}

    /// Whether what the name is called on is the scope of `def`, by the text.
    bool is_its(std::uint32_t def) {
        const std::string_view language = facts_.language;
        const auto scope = scope_of(facts_, def);
        if (language == "rust" && on_ == "super") {
            return module_around(facts_, cursor_.enclosing) == scope;
        }
        if (is_base()) {
            return false;
        }
        if (itself(on_, language) &&
            !own_word_declared(facts_, on_, cursor_.enclosing, cursor_.begin)) {
            const auto own = scope_at(facts_, cursor_.enclosing);
            // `self::veer()` of Rust, at the top of a file. `this` is nothing there.
            const bool path = cursor_.kind == Cursor::Kind::reference &&
                              facts_.refs.receiver_is_path[cursor_.index] != 0;
            return scope == own && (path || !own.empty());
        }
        if (scope.empty() ? !facts_.package.empty() && on_ == facts_.package
                          : spells(on_, scope) && !another_name(def)) {
            return true;
        }
        if (!asked_) {
            types_ = types_called_on(ask_, cursor_);
            asked_ = true;
        }
        return std::ranges::any_of(types_, [&](const Declared& type) {
            return type.in.facts == &facts_ && type.qualified() == scope;
        });
    }

    /// `super.veer()`: never the one of the class it is written in.
    bool is_base() const {
        return on_ == "super()" ||
               (facts_.language != "rust" && indexer::base_word(on_, facts_.language));
    }

private:
    /// Whether the first name of the receiver is an import's there, or a variable's of a function
    /// that `def` is not in.
    bool another_name(std::uint32_t def) const {
        const auto first = on_.substr(0, on_.find_first_of(".:\\"));
        if (std::ranges::any_of(facts_.imports.bound_names,
                                [&](const auto& bound) { return facts_.str(bound) == first; })) {
            return true;
        }
        const auto* names = ask_.view->names(ask_.stop);
        const auto* local =
            names == nullptr ? nullptr : names->index().definition(first, cursor_.begin);
        return local != nullptr && !names->index().scopes()[local->scope].file_scope &&
               analysis::extract::seen_within(facts_, def).empty();
    }

    Asked& ask_;
    const FileFacts& facts_;
    const Cursor& cursor_;
    std::string_view on_;
    std::vector<Declared> types_; // once `asked_`
    bool asked_ = false;
};

/// Whether `def` is a member that the bare name at `cursor` cannot mean.
bool takes_receiver(const FileFacts& facts, const Cursor& cursor, std::uint32_t def) {
    const bool lua = facts.language == "lua" || facts.language == "luau"; // `function M.veer()`
    if (!members_by_receiver(facts.language) ||
        (!analysis::extract::is_member(facts, def) &&
         analysis::extract::given_alone(facts, def).empty() &&
         !(lua && !scope_of(facts, def).empty()))) {
        return false;
    }
    // The body of a class of Python has its names, and no function, lambda or comprehension in it.
    const auto type = facts.defs.parent[def];
    return facts.language != "python" || type == kNone ||
           analysis::extract::class_seen_from(facts, cursor.begin, cursor.enclosing) != type;
}

/// Nothing speaks for any of `found` but the name, as for whatever else has it. `none`: they are
/// not meant, and what else has the name may be.
void guess(Asked& ask, const Cursor& cursor, bool none, std::vector<Symbol>& found) {
    std::set<Row> known;
    for (Symbol& each : found) {
        each.certain = false;
        each.namesake = true;
        if (each.row != kNoRow) {
            known.insert(each.row);
        }
    }
    if (none) {
        found.clear();
    }
    if (ask.ctx.snap) {
        add_namesakes(ask, cursor, known, found);
    }
}

} // namespace

void hold_to_sight(Asked& ask, const Cursor& cursor, std::vector<Symbol>& found) {
    const FileFacts& facts = ask.facts;
    const auto on = called_on(ask, cursor);
    if (!on) {
        const auto by_name = [&](const Symbol& each) {
            return !takes_receiver(facts, cursor, each.def);
        };
        if (std::ranges::any_of(found, by_name)) {
            std::erase_if(found, std::not_fn(by_name));
            tell_apart(ask, cursor, found);
            return;
        }
    }
    bool above = false; // `super.veer()`
    if (on) {
        Sight sight(ask, cursor, *on);
        const auto method = cursor.kind == Cursor::Kind::reference
                                ? means_a_method(facts, cursor.index)
                                : std::nullopt;
        std::erase_if(found, [&](const Symbol& each) {
            return !is_as_meant(facts, each.def, method); // `$other->map` is no `map()`
        });
        std::vector<Symbol> its;
        std::ranges::copy_if(found, std::back_inserter(its),
                             [&](const Symbol& each) { return sight.is_its(each.def); });
        // An object has none of the static functions of its class, and that none of the others:
        // `it.veer()` and `Late.veer()` are the base's.
        const auto of_class = [&](const Symbol& each) {
            return (facts.defs.modifiers[each.def] & analysis::extract::modifier::static_) != 0;
        };
        const auto of_object = [&](const Symbol& each) { return of_an_instance(facts, each.def); };
        if (static_apart(facts.language) &&
            (std::ranges::any_of(its, of_class) || std::ranges::any_of(its, of_object))) {
            if (const auto instance = asked_of_instance(ask, cursor)) {
                std::erase_if(its, [&](const Symbol& each) {
                    return *instance ? of_class(each) : of_object(each);
                });
            }
        }
        if (!its.empty()) {
            found = std::move(its);
            tell_apart(ask, cursor, found);
            return;
        }
        above = sight.is_base();
    }
    auto proven = proven_by_text(ask, cursor);
    if (auto member = member_meant(ask, cursor)) {
        // Of a type, by what the text says of the value; the index has not looked.
        member->symbol.certain = std::ranges::any_of(
            proven, [&](const Symbol& each) { return same_definition(each, member->symbol); });
        found = {std::move(member->symbol)};
        return;
    }
    if (!proven.empty()) {
        found = std::move(proven);
        return;
    }
    guess(ask, cursor, above, found);
}

} // namespace ulsp::lsp::detail
