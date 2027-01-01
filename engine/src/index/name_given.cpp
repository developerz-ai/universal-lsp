#include "index/name_given.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>

namespace ulsp::indexer {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::graph::names_type;
using analysis::index::Row;
using analysis::parse::field;
using analysis::parse::node_text;
using analysis::parse::parent_of;
using analysis::parse::type_of;

namespace {

constexpr std::string_view prototype = ".prototype";

/// What a script has its globals and its exports in, no object of a type.
bool holds_globals(std::string_view name) {
    constexpr std::array<std::string_view, 5> known{"exports", "module", "globalThis", "window",
                                                    "global"};
    return std::ranges::find(known, name) != known.end();
}

/// What Lua's `function t.open()` and `t.open = function` are given to: all of the whole name but
/// that of the function around it and its own.
std::string_view table_of(const FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    auto whole = facts.str(defs.qualified_name[def]);
    if (const auto up = defs.parent[def]; up != kNone) {
        const auto around = facts.str(defs.qualified_name[up]);
        whole.remove_prefix(
            whole.starts_with(around) && whole.size() > around.size() ? around.size() + 1 : 0);
    }
    const auto own = facts.defs.name[def].length;
    return whole.size() > own ? whole.substr(0, whole.size() - own - 1) : std::string_view{};
}

/// `till` of Ruby's `def till.open`, whose text up to the name is `head`; "" of `def open`.
std::string_view told_object(std::string_view head) {
    const auto dot = head.find_last_not_of(" \t");
    if (dot == std::string_view::npos || head[dot] != '.') {
        return {};
    }
    head = head.substr(0, dot);
    const auto from = std::ranges::find_if_not(head.rbegin(), head.rend(), name_byte).base();
    return head.substr(static_cast<std::size_t>(from - head.begin()));
}

/// Whether method `def` of Ruby may be one of something else than the class around it: it says of
/// what (`def till.open`), or the code between the two has a word for it (`Till.class_eval do`,
/// `Low = Class.new(Till) do`).
bool put_elsewhere(const FileFacts& facts, std::uint32_t def, std::string_view text) {
    const auto& defs = facts.defs;
    const auto begin = defs.range[def].bytes.begin;
    const auto name = defs.name_range[def].bytes.begin;
    if (const auto object = told_object(text.substr(begin, name - begin));
        !object.empty() && object != "self") { // `self` is what the block around it runs on
        return true;
    }
    const auto up = defs.parent[def];
    const auto from = up == kNone ? 0U : defs.range[up].bytes.begin;
    constexpr std::array<std::string_view, 5> words{"<<", "Class.new", "_eval", "_exec", "refine"};
    const auto code = text.substr(from, begin - from);
    return std::ranges::any_of(
        words, [&](std::string_view word) { return code.find(word) != std::string_view::npos; });
}

/// Whether the block of Ruby's `call` makes a type of its own: `Point = Struct.new(:x) do`.
bool makes_a_type(TSNode call, std::string_view text) {
    const auto method = node_text(field(call, "method"), text);
    return (method == "new" || method == "define") &&
           node_text(field(call, "receiver"), text) != "Class";
}

/// Whom the methods in the block of Ruby's `call` are given to; nothing where that is whom they
/// are without it.
std::optional<GivenTo> by_a_block(TSNode call, std::string_view text) {
    const auto method = node_text(field(call, "method"), text);
    const auto on = node_text(field(call, "receiver"), text);
    if (method == "refine" || (method == "new" && on == "Class")) {
        const TSNode arguments = field(call, "arguments");
        return GivenTo{ts_node_is_null(arguments)
                           ? std::string_view{}
                           : node_text(ts_node_named_child(arguments, 0), text),
                       false};
    }
    return analysis::extract::ruby_evaluates(method)
               ? std::optional(GivenTo{on, method.starts_with("instance_")})
               : std::nullopt;
}

/// Whether the method `subject` is the type's own, `static open()`, and no object's.
bool of_the_type(const IndexSnapshot& snap, const NameSubject& subject) {
    const Row row = snap.graph().ref(subject.nodes.front()).row;
    const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
    return (defs.modifiers[snap.row_def(row)] & analysis::extract::modifier::static_) != 0;
}

/// The code behind the `=` that follows the name that ends at `end`, "" where none does.
std::string_view first_value(std::string_view text, std::size_t end) {
    constexpr std::string_view space = " \t\r\n";
    const auto equals = text.find_first_not_of(space, end);
    if (equals == std::string_view::npos || text[equals] != '=' ||
        text.substr(equals + 1).starts_with('=')) {
        return {};
    }
    const auto value = text.find_first_not_of(space, equals + 1);
    return value == std::string_view::npos ? std::string_view{} : text.substr(value);
}

/// `Shape.new` and `::Shape` of Ruby's `Shape.new(1)` and `::Shape;`.
std::string_view constant_path(std::string_view code) {
    const auto end =
        std::ranges::find_if(code, [](char c) { return !name_byte(c) && c != '.' && c != ':'; });
    return code.substr(0, static_cast<std::size_t>(end - code.begin()));
}

/// Whether `value` of Ruby is an array, a text or the like, and not what a method of one gives:
/// `[Shape.new].first`.
bool is_literal(const ValueWritten& value) {
    constexpr std::array<std::string_view, 17> known{
        "array",         "chained_string", "complex",           "delimited_symbol",
        "float",         "hash",           "heredoc_beginning", "integer",
        "lambda",        "range",          "rational",          "regex",
        "simple_symbol", "string",         "string_array",      "subshell",
        "symbol_array"};
    return std::ranges::find(known, value.type) != known.end() ||
           (value.type == "unary" && value.text.size() > 1 && value.text[0] == '-' &&
            value.text[1] >= '0' && value.text[1] <= '9');
}

bool begins_a_constant(std::string_view name) {
    return !name.empty() && name.front() >= 'A' && name.front() <= 'Z';
}

/// Where `name` stands as what the file itself declares: the locals of a script are not those.
std::optional<std::uint32_t> at_top(const FileFacts& facts, std::string_view name) {
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == kNone && facts.str(facts.defs.name[d]) == name &&
            analysis::extract::given_to(facts, d).empty()) {
            return facts.defs.name_range[d].bytes.begin;
        }
    }
    return std::nullopt;
}

/// `Till.prototype` of `Till.prototype;`.
std::string_view path_at(std::string_view code) {
    const auto end = std::ranges::find_if(code, [](char c) { return !name_byte(c) && c != '.'; });
    return code.substr(0, static_cast<std::size_t>(end - code.begin()));
}

} // namespace

std::optional<GivenTo> NameSyntax::given_to(std::uint32_t begin, std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return std::nullopt;
    }
    TSNode up = parent_of(
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end));
    const auto told = [](const GivenTo& given) {
        return given.object.empty() || given.object == "self" ? std::nullopt : std::optional(given);
    };
    const auto object = type_of(up) == "singleton_method" ? node_text(field(up, "object"), text_)
                                                          : std::string_view{};
    const bool of_self = object == "self";
    if (!object.empty() && !of_self) {
        return told({object, true});
    }
    for (up = parent_of(up); !ts_node_is_null(up); up = parent_of(up)) {
        const auto type = type_of(up);
        if (type == "singleton_class") {
            return of_self ? std::nullopt : told({node_text(field(up, "value"), text_), true});
        }
        if (type == "class" || type == "module" || type == "method" || type == "singleton_method" ||
            (type == "call" && makes_a_type(up, text_))) {
            return std::nullopt;
        }
        if (const auto given = type == "call" ? by_a_block(up, text_) : std::nullopt) {
            const bool refined = node_text(field(up, "method"), text_) == "refine";
            return !of_self  ? told(*given)
                   : refined ? std::nullopt // the refinement's own
                             : told({given->object, true});
        }
    }
    return std::nullopt;
}

std::optional<ValueWritten> NameSyntax::value_of(std::uint32_t begin, std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return std::nullopt;
    }
    TSNode up = parent_of(
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end));
    while (type_of(up) == "scope_resolution") { // `Shop::S = 1`
        up = parent_of(up);
    }
    const TSNode value = field(up, type_of(up) == "pair" ? "value" : "right");
    return ts_node_is_null(value)
               ? std::nullopt
               : std::optional(ValueWritten{type_of(value), node_text(value, text_)});
}

std::optional<std::uint32_t> GivenMethods::at(std::uint32_t begin) const {
    const auto named = in_.named_at(begin);
    if (named.empty()) {
        return std::nullopt;
    }
    const auto def = named.front();
    const auto& facts = *in_.facts_;
    const auto language = in_.language_->id();
    if (!analysis::extract::callable(facts.defs.kind[def])) {
        return std::nullopt;
    }
    bool given = false;
    if (is_script(language)) { // `this.open = ..` is another rule's (added_definitions.hpp)
        const auto object = analysis::extract::given_to(facts, def);
        given = !object.empty() && object != "this" && object != analysis::extract::kExports;
    } else if (speech(language) == speech("lua")) {
        given = !table_of(facts, def).empty();
    } else if (language == "ruby") {
        given = put_elsewhere(facts, def, in_.text_);
    }
    return given ? std::optional(def) : std::nullopt;
}

std::optional<GivenTo> GivenMethods::given_to(std::uint32_t def, std::uint32_t begin) const {
    const auto& facts = *in_.facts_;
    if (in_.language_->id() == "ruby") {
        return in_.syntax().given_to(begin, begin + facts.defs.name[def].length);
    }
    if (!is_script(in_.language_->id())) {
        return GivenTo{table_of(facts, def), true};
    }
    auto object = analysis::extract::given_to(facts, def);
    const bool type = object.ends_with(prototype);
    object.remove_suffix(type ? prototype.size() : 0);
    return GivenTo{object, !type};
}

bool GivenMethods::may_be(const NameSubject& subject, std::uint32_t begin) const {
    if (!subject.member || subject.owner.empty() || in_.apart(subject)) {
        return false;
    }
    const auto def = at(begin);
    if (!def || in_.ours(subject, in_.rows_[*def])) {
        return false;
    }
    const auto given = given_to(*def, begin);
    return given && may_have(subject, *given, in_.facts_->defs.parent[*def], begin);
}

bool GivenMethods::may_have(const NameSubject& subject, const GivenTo& given, std::uint32_t scope,
                            std::uint32_t at) const {
    const auto& snap = in_.snap_;
    const auto& t = snap.symbols();
    const auto language = in_.language_->id();
    const auto root = first_part(given.object);
    const auto last = last_part(given.object);
    const bool constant = language == "ruby" && begins_a_constant(last);
    if (constant && constant_may_be(subject, last)) {
        return true;
    }
    const bool variable = root.size() == given.object.size() && is_a_variable(root, at);
    const bool a_type =
        !variable && (last == subject.owner || std::ranges::any_of(snap.exact(last), [&](Row row) {
                          return t.name(row) == last && names_type(t.kind[row]) &&
                                 speech(t.language(row)) == speech(language);
                      }));
    if (a_type) { // a table of Lua is the type and an object at once
        return in_.related(last, subject) &&
               (given.itself == of_the_type(snap, subject) || speech(language) == speech("lua"));
    }
    if (constant) {
        return false; // a library's, or a value that is none
    }
    if (given.object == analysis::extract::kUndecided) {
        return true; // `make().open = ..`
    }
    if (const auto rows = in_.binding(root, at); !rows.empty()) {
        return std::ranges::any_of(rows, [&](std::uint32_t row) {
            return !in_.outside(in_.facts_->str(in_.facts_->imports.spec[row]));
        });
    }
    if (root == "this" || root == "self") {
        return true; // `this.till.open = ..`: a field, of which no type is told
    }
    return root.size() == given.object.size()
               ? made_one(subject, root, scope, at)
               : in_.declares(root) || (!holds_globals(root) && !in_.outside_name(root));
}

bool GivenMethods::is_a_variable(std::string_view name, std::uint32_t at) const {
    const auto local = in_.syntax().in_sight(name, at);
    const auto end = local ? local->at + static_cast<std::uint32_t>(name.size()) : 0U;
    if (!local || in_.import_at(local->at, end)) {
        return false;
    }
    if (speech(in_.language_->id()) == speech("lua")) { // `local Door = {}` may be a type
        return first_value(in_.text_, end).empty();
    }
    return std::ranges::none_of(in_.named_at(local->at), [&](std::uint32_t def) {
        return analysis::extract::names_type(in_.facts_->defs.kind[def]);
    });
}

bool GivenMethods::constant_may_be(const NameSubject& subject, std::string_view name) const {
    const auto& t = in_.snap_.symbols();
    const auto& defs = in_.facts_->defs;
    bool here = false;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        if (defs.kind[d] == analysis::extract::DefKind::constant &&
            in_.facts_->str(defs.name[d]) == name) {
            here = true;
            const auto at = defs.name_range[d].bytes;
            const auto value = in_.syntax().value_of(at.begin, at.end);
            if (!(value && is_literal(*value)) &&
                value_may_be(subject, first_value(in_.text_, at.end))) {
                return true;
            }
        }
    }
    // The value that another file gives it is not at hand.
    return !here && std::ranges::any_of(in_.snap_.exact(name), [&](Row row) {
        return t.name(row) == name && t.kind[row] == analysis::graph::NodeKind::constant &&
               t.language(row) == "ruby";
    });
}

bool GivenMethods::value_may_be(const NameSubject& subject, std::string_view value) const {
    constexpr std::string_view making = ".new";
    const auto path = constant_path(value);
    const bool made = path.ends_with(making);
    const auto of = last_part(path.substr(0, path.size() - (made ? making.size() : 0)));
    const auto& t = in_.snap_.symbols();
    bool known = false;
    for (const Row row : in_.snap_.exact(of)) {
        if (t.name(row) == of && t.language(row) == "ruby") {
            known = true;
            if (names_type(t.kind[row])) { // `S = Shape.new`, else the type by another name
                return in_.related(of, subject) && made != of_the_type(in_.snap_, subject);
            }
        }
    }
    return known || !made || !begins_a_constant(of); // else a library makes it
}

bool GivenMethods::made_one(const NameSubject& subject, std::string_view name, std::uint32_t scope,
                            std::uint32_t at) const {
    const auto& facts = *in_.facts_;
    if (const auto seen = facts.binding_at(in_.tables().bindings(name), scope, at); seen.row) {
        return !of_the_type(in_.snap_, subject) &&
               in_.by_type(facts.str(facts.bindings.type[*seen.row]), subject) == ByType::open;
    }
    const auto local = in_.syntax().in_sight(name, at);
    const auto declared = local ? std::optional(local->at) : at_top(facts, name);
    if (!declared) {
        return in_.declares(name) || (!holds_globals(name) && !in_.outside_name(name));
    }
    const auto named = in_.named_at(*declared);
    if (std::ranges::any_of(named, [&](std::uint32_t def) {
            const auto kind = facts.defs.kind[def];
            return analysis::extract::callable(kind) || analysis::extract::names_type(kind);
        })) {
        return false; // `function api() {}`, which is given what it has
    }
    const auto value = first_value(in_.text_, *declared + name.size());
    const auto path = path_at(value);
    if (path.ends_with(prototype)) {
        return may_have(subject, {path.substr(0, path.size() - prototype.size()), false}, scope,
                        *declared);
    }
    // `{}` is no object of a type yet, and what a module hands out is none.
    return !value.starts_with('{') && !value.starts_with('[') && path != "function" &&
           path != "class" && !holds_globals(first_part(path));
}

} // namespace ulsp::indexer
