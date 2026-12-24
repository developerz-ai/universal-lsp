#include "index/name_syntax.hpp"

#include "analysis/parse/injections.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::is_prose;
using analysis::extract::names_it;
using analysis::parse::node_text;

bool whole_word(std::string_view text, std::size_t begin, std::size_t end) noexcept {
    const bool before = begin > 0 && name_byte(text[begin]) && name_byte(text[begin - 1]);
    const bool after = end < text.size() && name_byte(text[end - 1]) && name_byte(text[end]);
    return !before && !after;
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

} // namespace

NameSyntax::NameSyntax(const analysis::parse::Language& language,
                       const analysis::parse::LanguageRegistry& languages, std::string_view text,
                       const analysis::extract::FileFacts& facts, std::stop_token stop)
    : languages_(languages), text_(text), facts_(facts), stop_(std::move(stop)) {
    auto parsed = analysis::parse::parse({language.ts_language(), text, nullptr, {}}, stop_);
    Tree& own = trees_.emplace_back();
    own.language = &language;
    if (parsed) {
        own.tree = std::move(parsed.value());
    }
}

void NameSyntax::embed() {
    embedded_ = true;
    const Tree& own = trees_.front();
    if (!own.tree) {
        return;
    }
    const auto queries = own.language->scope_queries();
    const auto& injections = queries->injections;
    if (!injections) {
        return;
    }
    auto scan = analysis::parse::find_injections(
        *injections, ts_tree_root_node(own.tree.get()), text_,
        {.match_limit = own.language->rules().match_limit, .stop = stop_, .locals = nullptr});
    for (auto& region : scan.regions) {
        const auto* guest = languages_.find_by_name(region.language_name);
        if (guest == nullptr) {
            continue;
        }
        auto parsed =
            analysis::parse::parse({guest->ts_language(), text_, nullptr, region.ranges}, stop_);
        if (!parsed) {
            return;
        }
        Tree& tree = trees_.emplace_back();
        tree.language = guest;
        tree.tree = std::move(parsed.value());
        tree.ranges = std::move(region.ranges);
    }
}

NameSyntax::Tree* NameSyntax::covering(std::uint32_t offset) {
    if (!embedded_) {
        embed();
    }
    for (Tree& tree : trees_) {
        if (std::ranges::any_of(tree.ranges, [&](const TSRange& r) {
                return r.start_byte <= offset && offset < r.end_byte;
            })) {
            return &tree;
        }
    }
    return trees_.front().tree ? &trees_.front() : nullptr;
}

const analysis::parse::LocalsIndex* NameSyntax::locals(Tree& tree) {
    if (!tree.asked) {
        tree.asked = true;
        const auto queries = tree.language->scope_queries();
        if (const auto& found = queries->locals) {
            analysis::parse::RunResult result;
            tree.locals.emplace(analysis::parse::LocalsIndex::build(
                *found, ts_tree_root_node(tree.tree.get()), text_,
                {.match_limit = tree.language->rules().match_limit,
                 .stop = stop_,
                 .locals = nullptr},
                result));
        }
    }
    return tree.locals ? &*tree.locals : nullptr;
}

bool NameSyntax::declares(std::string_view name) {
    if (!embedded_) {
        embed();
    }
    return std::ranges::any_of(trees_, [&](Tree& tree) {
        const auto* index = tree.tree ? locals(tree) : nullptr;
        return index != nullptr && std::ranges::any_of(index->definitions(), [&](const auto& d) {
                   return d.name == name;
               });
    });
}

NameSyntax::Node NameSyntax::node(std::uint32_t begin, std::uint32_t end) {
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
            .above = ts_node_is_null(parent) ? std::string_view{} : ts_node_type(parent),
            .language = tree->language->id()};
}

NameSyntax::Attribute NameSyntax::attribute(std::uint32_t at) {
    if (!embedded_) {
        embed();
    }
    const auto in = [&](const TSRange& r) { return r.start_byte <= at && at < r.end_byte; };
    for (const Tree& tree : trees_) { // a directive's value is a script's, its name the page's
        if (!tree.tree || tree.language->id() == "php" || // `#[Route]` is another attribute
            !analysis::extract::is_page(tree.language->id()) ||
            (!tree.ranges.empty() && std::ranges::none_of(tree.ranges, in))) {
            continue;
        }
        TSNode node =
            ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), at, at + 1);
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

std::optional<NameSyntax::Scope> NameSyntax::scope_of(std::uint32_t begin, std::uint32_t end) {
    Tree* tree = covering(begin);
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
    return index == nullptr || index->scopes()[scope].file_scope ? Scope{tree->language, 0}
                                                                 : Scope{tree, scope};
}

std::optional<std::uint32_t> NameSyntax::local(Tree& tree, TSNode node) {
    const auto* index = locals(tree);
    const auto* definition = index != nullptr ? index->inner_definition(node, text_) : nullptr;
    if (definition == nullptr) {
        return std::nullopt;
    }
    // `def f(): from conf import run` binds the imported symbol, no variable.
    if (std::ranges::any_of(facts_.imports.range, [&](const analysis::extract::Range& r) {
            return r.bytes.begin <= definition->position && definition->position < r.bytes.end;
        })) {
        return std::nullopt;
    }
    // A class or function named in itself: its own name, no variable of its body.
    for (std::size_t d = 0; d < facts_.defs.size(); ++d) {
        const auto name = facts_.defs.name_range[d].bytes;
        const auto whole = facts_.defs.range[d].bytes;
        const auto at = ts_node_start_byte(node);
        if (name.begin <= definition->position && definition->position < name.end &&
            whole.begin <= at && at < whole.end) {
            return std::nullopt;
        }
    }
    const auto& scope = index->scopes()[definition->scope];
    if (declared_outer(text_.substr(scope.begin, scope.end - scope.begin), definition->name)) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(definition->position);
}

bool holds_module(std::string_view text, std::string_view name) {
    const auto after = [&](std::size_t at) {
        return text.substr(std::min(text.find_first_not_of(" \t\r\n", at), text.size()));
    };
    for (auto at = text.find(name); at != std::string_view::npos; at = text.find(name, at + 1)) {
        if (at > 0 && name_byte(text[at - 1])) {
            continue;
        }
        auto rest = after(at + name.size());
        if (!rest.starts_with('=')) {
            continue;
        }
        rest = after(static_cast<std::size_t>(rest.data() - text.data()) + 1);
        if (rest.starts_with("await")) {
            rest = after(static_cast<std::size_t>(rest.data() - text.data()) + 5);
        }
        if (rest.starts_with("import(") || rest.starts_with("require(")) {
            return true;
        }
    }
    return false;
}

bool NameSyntax::beside_import(const Tree& tree, std::uint32_t begin, std::uint32_t end) const {
    TSNode node = ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), begin, end);
    while (!ts_node_is_null(node)) {
        const std::string_view type = ts_node_type(node);
        if (type.ends_with("_statement") || type.ends_with("_declaration")) {
            const auto code = node_text(node, text_);
            return code.find("import(") != std::string_view::npos ||
                   code.find("require(") != std::string_view::npos;
        }
        node = analysis::parse::parent_of(node);
    }
    return false;
}

NamePlace NameSyntax::read(Tree& tree, std::uint32_t begin, std::uint32_t end) {
    using Kind = NamePlace::Kind;
    const std::string_view name = text_.substr(begin, end - begin);
    const auto& rules = tree.language->rules().receivers;
    const TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), begin, end);
    if (ts_node_is_null(node)) {
        return {};
    }
    const std::string_view type = ts_node_type(node);
    const bool exact = ts_node_start_byte(node) == begin && ts_node_end_byte(node) == end;
    if (is_prose(type)) {
        return {names_it(text_, begin, name.size()) ? Kind::quoted : Kind::text, {}, false};
    }
    std::string_view above;
    if (exact) {
        if (!ts_node_is_named(node)) {
            return {Kind::text, {}, false}; // the language's own word (`get`, `default`)
        }
        const TSNode parent = analysis::parse::parent_of(node);
        above = ts_node_is_null(parent) ? std::string_view{} : ts_node_type(parent);
        if (names_a_label(above, tree.language->id())) {
            return {Kind::other_name, {}, false};
        }
        // Lua's `{ run = 1 }`; `{ [run] = 1 }` and `{ run }` read the variable.
        if (above == "field" && tree.language->id() == "lua" &&
            ts_node_start_byte(parent) == begin &&
            ts_node_eq(ts_node_child_by_field_name(parent, "name", 4), node)) {
            return {Kind::key, {}, false};
        }
        if (above == "variable_name" && begin > 0 &&
            accessor_before(text_, begin - 1, rules).kind == Accessor::Kind::none) {
            return {Kind::local, {}, false}; // PHP `$run`; a static property is `self::$run`
        }
    } else if (ts_node_child_count(node) == 0 && !opaque(type)) {
        std::string_view token = node_text(node, text_);
        while (!token.empty() && space(token.back())) {
            token.remove_suffix(1); // Elixir's `run: `
        }
        if (token.starts_with(':') && token.substr(1) == name) {
            return {Kind::plain, {}, false}; // `send(:run)`, `apply(m, :run, [])`
        }
        if (token.ends_with(':') && token.substr(0, token.size() - 1) == name) {
            return {Kind::key, {}, false};
        }
        const auto word = token.substr(std::min(token.find_first_not_of('@'), token.size()));
        if (word == name) {
            return {Kind::key, {}, false}; // Ruby `@run`: the object's own
        }
        if (one_word(token)) {
            return {Kind::other_name, {}, false};
        }
    }
    const std::uint32_t sigil = above == "variable_name" ? 1U : 0U;
    const Accessor accessor = accessor_before(text_, begin - sigil, rules);
    // C++ `auto f() -> run<T>`, `-> run::iterator`: neither a type nor what qualifies
    // one is a member, whatever the arrow looks like.
    const bool returned = (type == "type_identifier" || type == "namespace_identifier") &&
                          text_.substr(accessor.begin).starts_with("->");
    // The period that ends the comment above is none either.
    const auto written = [&] {
        const auto from = static_cast<std::uint32_t>(accessor.begin);
        const TSNode at =
            ts_node_descendant_for_byte_range(ts_tree_root_node(tree.tree.get()), from, from + 1);
        return ts_node_is_null(at) || !is_prose(ts_node_type(at));
    };
    // SCSS's `tokens.$gap` is `$gap`, whatever the file calls the module it is from.
    const bool sheet = tree.language->id() == "scss" || tree.language->id() == "css";
    if (accessor.kind != Accessor::Kind::none && !returned && !sheet && written()) {
        auto receiver = receiver_before(text_, accessor.begin, rules);
        if (receiver.starts_with('@') && tree.language->id() != "ruby") {
            receiver.remove_prefix(1); // a decorator: `@module.run`
        }
        if (accessor.kind == Accessor::Kind::path) {
            return {Kind::path, receiver, false};
        }
        if (above == "component_name") {
            return {Kind::plain, {}, false}; // HEEx's `<.card>`, `<Layouts.app>`
        }
        return {receiver.empty() ? Kind::key : Kind::member, receiver, false};
    }
    // Rust's `Till { run }` has the name in a node of its own.
    const bool shorthand = contains_any(type, {"shorthand"}) || contains_any(above, {"shorthand"});
    if (!shorthand &&
        (contains_any(type, {"property_identifier", "field_identifier", "hash_key"}) ||
         above == "literal_element" || contains_any(above, {"argument_label"}))) {
        // Go's `T{run: 1}` spells the key as any other element.
        std::size_t next = end;
        while (next < text_.size() && space(text_[next])) {
            ++next;
        }
        if (above != "literal_element" || (next < text_.size() && text_[next] == ':')) {
            return {Kind::key, {}, false};
        }
    }
    // `total = total(rows)` calls the method, whatever variable has its name too.
    const std::string_view spoken = tree.language->id();
    const bool method =
        (spoken == "ruby" || spoken == "java" || spoken == "kotlin" || spoken == "elixir") &&
        end < text_.size() && text_[end] == '(';
    const auto* index = exact ? locals(tree) : nullptr;
    const auto* itself = index == nullptr ? nullptr : index->inner_definition(node, text_);
    if (itself != nullptr && !itself->member_of.empty()) {
        return {Kind::key, {}, false}; // a JSX tag
    }
    const auto declared = exact && !method ? local(tree, node) : std::nullopt;
    NamePlace place{declared ? Kind::local : Kind::plain, {}, shorthand};
    place.declared = declared.value_or(0);
    place.pattern = contains_any(type, {"pattern"}) || contains_any(above, {"pattern"});
    return place;
}

} // namespace ulsp::indexer
