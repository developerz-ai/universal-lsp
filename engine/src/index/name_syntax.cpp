#include "index/name_syntax.hpp"

#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::in_a_program;
using analysis::extract::is_prose;
using analysis::extract::is_string;
using analysis::extract::names_it;
using analysis::parse::node_text;

bool whole_word(std::string_view text, std::size_t begin, std::size_t end) noexcept {
    const bool before = begin > 0 && name_byte(text[begin]) && name_byte(text[begin - 1]);
    const bool after = end < text.size() && name_byte(text[end - 1]) && name_byte(text[end]);
    return !before && !after;
}

bool has_word(std::string_view text, std::string_view word) noexcept {
    for (auto at = text.find(word); at != std::string_view::npos; at = text.find(word, at + 1)) {
        if (whole_word(text, at, at + word.size())) {
            return true;
        }
    }
    return false;
}

namespace {

bool space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

bool contains_any(std::string_view type, std::initializer_list<std::string_view> parts) {
    return std::ranges::any_of(
        parts, [&](std::string_view part) { return type.find(part) != std::string_view::npos; });
}

/// Code a grammar keeps as one token: a macro's body, an unread script.
bool opaque(std::string_view type) {
    return contains_any(type, {"preproc", "raw_text"});
}

/// A name in a node of type `above` is a label: `done:`, `goto done;`, `break outer;`, Lua's
/// `::done::`, Rust's `'a`. C#'s `goto case Red;` is not told apart.
bool names_a_label(std::string_view above, std::string_view language) {
    return above == "lifetime" || above == "label" || above == "labeled_statement" ||
           above == "label_statement" || above == "break_statement" ||
           above == "continue_statement" || (above == "goto_statement" && language != "csharp");
}

/// A name token of one spelling: `my-run`, `run?`, `$run`.
bool one_word(std::string_view token) {
    return std::ranges::all_of(token, [](char c) {
        return name_byte(c) ||
               std::string_view("-?!$@.*+/<>=&~%").find(c) != std::string_view::npos;
    });
}

/// Offset past the whitespace that ends at `at`.
std::size_t before_space(std::string_view text, std::size_t at) {
    while (at > 0 && space(text[at - 1])) {
        --at;
    }
    return at;
}

struct Accessor {
    enum class Kind : std::uint8_t { none, member, path };
    Kind kind = Kind::none;
    std::size_t begin = 0; // where it starts
};

/// The accessor that ends just before `at` (whitespace skipped).
Accessor accessor_before(std::string_view text, std::size_t at,
                         const analysis::extract::ReceiverRules& rules) {
    const std::size_t end = before_space(text, at);
    const auto ends = [&](std::string_view s) { return text.substr(0, end).ends_with(s); };
    if (ends("::")) {
        return {Accessor::Kind::path, end - 2};
    }
    if (ends(".")) {
        if (ends("..")) {
            return {}; // a spread or a range
        }
        const bool optional = ends("?.") || ends("&.") || ends("!.");
        return {Accessor::Kind::member, end - (optional ? 2U : 1U)};
    }
    if (rules.arrow && ends("->")) {
        return {Accessor::Kind::member, end - (ends("?->") ? 3U : 2U)};
    }
    if (rules.colon && ends(":") && end == at) {
        return {Accessor::Kind::member, end - 1};
    }
    return {};
}

/// What stands before the accessor that begins at `at`: `a.b` as written, `?`
/// for an expression no chain of names spells, "" for nothing. A module loaded
/// in place (`require('./x').run`) is the word that loads it.
std::string_view receiver_before(std::string_view text, std::size_t at,
                                 const analysis::extract::ReceiverRules& rules) {
    const std::size_t end = before_space(text, at);
    std::size_t begin = end;
    for (;;) {
        std::size_t word = begin;
        while (word > 0 &&
               (name_byte(text[word - 1]) || text[word - 1] == '$' || text[word - 1] == '@')) {
            --word;
        }
        if (word == begin) {
            break;
        }
        const Accessor inner = accessor_before(text, word, rules);
        if (inner.kind == Accessor::Kind::none) {
            return text.substr(word, end - word);
        }
        begin = before_space(text, inner.begin);
        const bool apart =
            begin != inner.begin &&
            text.substr(begin, inner.begin - begin).find('\n') == std::string_view::npos;
        if (begin == 0 || (apart && inner.kind == Accessor::Kind::path)) {
            return text.substr(word, end - word); // `::a.b`, `return ::a::b`: from the root
        }
    }
    if (begin == 0) {
        return {};
    }
    if (text[begin - 1] != ')') {
        // `{ .run = 1 }`, `Kind.run` spelled `.run`: nothing is before it.
        const bool expression =
            std::string_view("]}>\"'`!?").find(text[begin - 1]) != std::string_view::npos;
        return expression || begin != end ? "?" : std::string_view{};
    }
    constexpr std::size_t furthest = 400;
    std::size_t depth = 0;
    for (std::size_t i = begin; i > 0 && begin - i < furthest; --i) {
        const char c = text[i - 1];
        depth += c == ')' ? 1U : 0U;
        if (c != '(' || --depth != 0) {
            continue;
        }
        const std::size_t stop = before_space(text, i - 1);
        std::size_t word = stop;
        while (word > 0 && name_byte(text[word - 1])) {
            --word;
        }
        const auto called = text.substr(word, stop - word);
        const bool loads = called == "require" || called == "import" || called == "__import__" ||
                           called == "import_module";
        return loads ? called : "?";
    }
    return "?";
}

/// `global run` / `nonlocal run` between `scope`'s ends: what looks like a local
/// assignment writes the outer name.
bool declared_outer(std::string_view scope, std::string_view name) {
    for (const std::string_view keyword : {"global", "nonlocal"}) {
        for (auto at = scope.find(keyword); at != std::string_view::npos;
             at = scope.find(keyword, at + 1)) {
            const auto line = scope.substr(at, scope.find('\n', at) - at);
            if (line.find(name) != std::string_view::npos) {
                return true;
            }
        }
    }
    return false;
}

/// Whether `string` is a program that has the name at `at`. What stands alone as a statement is a
/// docstring: its examples are there to be read.
bool runs_name(TSNode string, std::string_view text, std::uint32_t at, std::size_t length) {
    using analysis::parse::type_of;
    if (!is_string(type_of(string)) ||
        !in_a_program(text, {.begin = ts_node_start_byte(string), .end = ts_node_end_byte(string)},
                      at, length)) {
        return false;
    }
    auto above = analysis::parse::parent_of(string);
    while (is_string(type_of(above))) {
        above = analysis::parse::parent_of(above);
    }
    return type_of(above) != "expression_statement";
}

} // namespace

bool behind_an_accessor(std::string_view text, std::size_t at,
                        const analysis::extract::ReceiverRules& rules) {
    return accessor_before(text, at, rules).kind != Accessor::Kind::none;
}

const NameSyntax::Tree* NameSyntax::covering(std::uint32_t offset) {
    return parsed().covering(offset, stop_);
}

const analysis::parse::LocalsIndex* NameSyntax::locals(const Tree& tree) {
    return parsed().locals(tree, stop_);
}

NamePlace NameSyntax::read_place(std::uint32_t begin, std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr) {
        return {};
    }
    NamePlace place = read(*tree, begin, end);
    place.language = tree->language;
    place.loaded = (place.shorthand || place.kind == NamePlace::Kind::key ||
                    place.kind == NamePlace::Kind::member) &&
                   beside_import(*tree, begin, end);
    if (place.receiver.empty() && (place.shorthand || place.kind == NamePlace::Kind::key)) {
        place.receiver = taken_out_of(*tree, begin, end);
    }
    if (tree->tree) {
        const TSNode node =
            ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end);
        const auto spoken = tree->language->id();
        place.projected = spoken == "csharp" && projected(text_, node);
        const bool bare = place.kind == NamePlace::Kind::plain && place.receiver.empty();
        if (const auto called = bare ? given_bare(text_, node, spoken) : std::nullopt) {
            place.given = true;
            place.receiver = *called;
        }
    }
    return place;
}

SyntaxNode NameSyntax::read_node(std::uint32_t begin, std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return {};
    }
    const TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end);
    if (ts_node_is_null(node)) {
        return {};
    }
    const TSNode parent = analysis::parse::parent_of(node);
    return {.type = ts_node_type(node),
            .above = analysis::parse::type_of(parent),
            .language = tree->language->id()};
}

SyntaxAttribute NameSyntax::read_attribute(std::uint32_t at) {
    const auto in = [&](const TSRange& r) { return r.start_byte <= at && at < r.end_byte; };
    // A directive's value is a script's, its name the page's.
    for (const Tree* tree : parsed().trees(stop_)) {
        if (!tree->tree || tree->language->id() == "php" || // `#[Route]` is another attribute
            !analysis::extract::is_page(tree->language->id()) ||
            (!tree->ranges.empty() && std::ranges::none_of(tree->ranges, in))) {
            continue;
        }
        TSNode node =
            ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), at, at + 1);
        for (int up = 0; up < 5 && !ts_node_is_null(node); ++up) {
            const std::string_view type = ts_node_type(node);
            if (type == "attribute" || type == "directive_attribute" ||
                type == "special_attribute") {
                const auto text = node_text(node, text_);
                const auto equals = std::min(text.find('='), text.size());
                const auto name = text.substr(0, before_space(text, equals));
                return {.name = name, .value = at >= ts_node_start_byte(node) + equals};
            }
            node = analysis::parse::parent_of(node);
        }
    }
    return {};
}

std::optional<SyntaxScope> NameSyntax::read_scope(std::uint32_t begin, std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return std::nullopt;
    }
    const TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end);
    if (ts_node_is_null(node)) {
        return std::nullopt;
    }
    const auto* index = locals(*tree);
    const auto scope = index == nullptr ? 0U : index->scope_around(node);
    if (index == nullptr || index->scopes()[scope].file_scope) {
        return SyntaxScope{.file = tree->language};
    }
    return SyntaxScope{.tree = parsed().index_of(*tree), .scope = scope};
}

std::optional<std::uint32_t> NameSyntax::local(const Tree& tree, TSNode node) {
    const auto* index = locals(tree);
    const auto* definition = index != nullptr ? index->inner_definition(node, text_) : nullptr;
    if (definition == nullptr) {
        return std::nullopt;
    }
    const auto position = static_cast<std::uint32_t>(definition->position);
    // `def f(): from conf import run` binds the imported symbol, no variable.
    if (tables_.statement(position, position + 1)) {
        return std::nullopt;
    }
    // A class or function named in itself: its own name, no variable of its body.
    const auto at = ts_node_start_byte(node);
    for (const auto d : tables_.named_at(position)) {
        const auto whole = facts_.defs.range[d].bytes;
        if (whole.begin <= at && at < whole.end) {
            return std::nullopt;
        }
    }
    const auto [outer, fresh] = outer_.try_emplace(
        {&tree, std::size_t{definition->scope}, std::string(definition->name)}, false);
    if (fresh) {
        const auto& scope = index->scopes()[definition->scope];
        outer->second =
            declared_outer(text_.substr(scope.begin, scope.end - scope.begin), definition->name);
    }
    return outer->second ? std::nullopt : std::optional(position);
}

NamePlace NameSyntax::read(const Tree& tree, std::uint32_t begin, std::uint32_t end) {
    using Kind = NamePlace::Kind;
    const std::string_view name = text_.substr(begin, end - begin);
    const auto& rules = tree.language->rules().receivers;
    TSNode node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), begin, end);
    if (ts_node_is_null(node)) {
        return {};
    }
    const auto spans = [&](TSNode at) {
        return ts_node_start_byte(at) == begin && ts_node_end_byte(at) == end;
    };
    const bool exact = spans(node);
    // Kotlin's `door.open()`, C#'s `row.value`: a word of the language that is a name there stands
    // in the node of one.
    if (const TSNode name_node = analysis::parse::parent_of(node);
        exact && !ts_node_is_named(node) && !ts_node_is_null(name_node) && spans(name_node) &&
        analysis::parse::type_of(name_node).ends_with("identifier")) {
        node = name_node;
    }
    const std::string_view type = ts_node_type(node);
    if (is_prose(node, tree.quotes_lost)) {
        if (const auto read = read_by_a_string(tree, node, begin, name)) {
            return *read;
        }
        const bool spelled =
            names_it(text_, begin, name.size()) || runs_name(node, text_, begin, name.size());
        return {spelled ? Kind::quoted : Kind::text, {}, false};
    }
    std::string_view above;
    if (exact) {
        if (!ts_node_is_named(node)) {
            // the language's own word (`get`, `default`)
            return {Kind::text, {}, false};
        }
        const TSNode parent = analysis::parse::parent_of(node);
        above = analysis::parse::type_of(parent);
        if (names_a_label(above, tree.language->id())) {
            return {Kind::other_name, {}, false};
        }
        if (const auto called = labelled_call(text_, node)) {
            return {Kind::label, *called, false};
        }
        if (const auto member = named_in_a_clause(text_, node, tree.language->id())) {
            return *member;
        }
        // Python's `case Till(run=1):`; what stands behind the `=` is a pattern.
        if (above == "keyword_pattern" && ts_node_start_byte(parent) == begin) {
            return {Kind::key, {}, false};
        }
        // Lua's `{ run = 1 }`; `{ [run] = 1 }` and `{ run }` read the variable.
        if (above == "field" && tree.language->id() == "lua" &&
            ts_node_start_byte(parent) == begin &&
            ts_node_eq(analysis::parse::field(parent, "name"), node)) {
            return {Kind::key, {}, false};
        }
        if (above == "variable_name" && begin > 0 &&
            accessor_before(text_, begin - 1, rules).kind == Accessor::Kind::none) {
            // PHP `$run`; a static property is `self::$run`
            return {Kind::local, {}, false};
        }
    } else if (ts_node_child_count(node) == 0 && !opaque(type) && !is_prose(type)) {
        std::string_view token = node_text(node, text_);
        while (!token.empty() && space(token.back())) {
            // Elixir's `run: `
            token.remove_suffix(1);
        }
        if (token.starts_with(':') && token.substr(1) == name) {
            // `send(:run)`, `apply(m, :run, [])`
            return {Kind::plain, {}, false};
        }
        if (token.ends_with(':') && token.substr(0, token.size() - 1) == name) {
            return {Kind::key, {}, false};
        }
        const auto word = token.substr(std::min(token.find_first_not_of('@'), token.size()));
        if (word == name) {
            // Ruby `@run`: the object's own
            return {Kind::key, {}, false};
        }
        // HEEx's `{@till.run}` is Elixir, which is not read in a `~H`.
        if (one_word(token) && type != "expression_value") {
            return {Kind::other_name, {}, false};
        }
    }
    if (tree.language->id() == "dart" && begin != 0 && cascaded(text_, begin)) {
        return {Kind::member, "?", false};
    }
    const std::uint32_t sigil = above == "variable_name" ? 1U : 0U;
    const Accessor accessor = accessor_before(text_, begin - sigil, rules);
    // C++ `auto f() -> run<T>`, `-> run::iterator`: neither a type nor what qualifies one is a
    // member, whatever the arrow looks like.
    const bool returned = (type == "type_identifier" || type == "namespace_identifier") &&
                          text_.substr(accessor.begin).starts_with("->");
    // The period that ends the comment above is none either.
    const auto written = [&] {
        const auto from = static_cast<std::uint32_t>(accessor.begin);
        const TSNode at =
            ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), from, from + 1);
        if (ts_node_is_null(at) || !is_prose(ts_node_type(at))) {
            return true;
        }
        // Where the quotes are lost a comment is read as a string too: `# of the net.`
        return !is_prose(at, tree.quotes_lost) &&
               text_.substr(accessor.begin, begin - accessor.begin).find('\n') ==
                   std::string_view::npos;
    };
    // SCSS's `tokens.$gap` is `$gap`, whatever the file calls the module it is from.
    const bool sheet = tree.language->id() == "scss" || tree.language->id() == "css";
    if (accessor.kind != Accessor::Kind::none && !returned && !sheet && written()) {
        if (tree.language->id() == "elm" && accessor.begin != 0 &&
            space(text_[accessor.begin - 1])) {
            return {Kind::key, {}, false}; // `List.map .run tills`: a function that reads it
        }
        auto receiver = receiver_before(text_, accessor.begin, rules);
        if (receiver.starts_with('@') && tree.language->id() != "ruby") {
            // a decorator: `@module.run`
            receiver.remove_prefix(1);
        }
        if (const auto cut = receiver.rfind("::");
            cut != std::string_view::npos && tree.language->id() == "julia") {
            receiver.remove_prefix(cut + 2); // `x::P1.Base`: `x` is of the type behind it
        }
        if (accessor.kind == Accessor::Kind::path) {
            return {Kind::path, receiver, false};
        }
        if (above == "component_name") {
            // HEEx's `<.card>`, `<Layouts.app>`
            return {Kind::plain, {}, false};
        }
        return {receiver.empty() ? Kind::key : Kind::member, receiver, false};
    }
    // Rust's `Till { run }` has the name in a node of its own.
    const bool shorthand = contains_any(type, {"shorthand"}) || contains_any(above, {"shorthand"});
    if (!shorthand && (contains_any(type, {"property_"
                                           "identifier",
                                           "field_identifier", "hash_key"}) ||
                       above == "literal_element" ||
                       contains_any(above, {"argument_"
                                            "label"}))) {
        // Go's `T{run: 1}` spells the key as any other element.
        std::size_t next = end;
        while (next < text_.size() && space(text_[next])) {
            ++next;
        }
        if (above != "literal_"
                     "element" ||
            (next < text_.size() && text_[next] == ':')) {
            return {Kind::key, {}, false};
        }
    }
    // `total = total(rows)` calls the method, whatever variable has its name too.
    const std::string_view spoken = tree.language->id();
    const bool method =
        (spoken == "ruby" || spoken == "java" || spoken == "kotlin" || spoken == "elixir") &&
        end < text_.size() && text_[end] == '(';
    // Rust: a name in a `use` is no variable, nor is a type's but for the `N` of `Grid<N>`. To
    // know the variables of the file is a query of its own, over all of it.
    const bool no_variable =
        spoken == "rust" && ((type == "type_identifier" && above != "type_arguments") ||
                             tables_.statement(begin, end).has_value());
    const auto* index = exact && !no_variable ? locals(tree) : nullptr;
    const auto* itself = index == nullptr ? nullptr : index->inner_definition(node, text_);
    if (itself != nullptr && !itself->member_of.empty()) {
        return {Kind::key, {}, false}; // a JSX tag
    }
    const auto declared = index != nullptr && !method ? local(tree, node) : std::nullopt;
    NamePlace place{declared ? Kind::local : Kind::plain, {}, shorthand};
    place.declared = declared.value_or(0);
    place.pattern = contains_any(type, {"pattern"}) || contains_any(above, {"pattern"});
    return place;
}

} // namespace ulsp::indexer
