#include "typescript_signatures.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "parameter_list.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

// Any part is null where the code has none, or is half typed: what is read of one here asks.
using parse::field;
using parse::type_of;

TSNode first_child(TSNode node) {
    return ts_node_is_null(node) ? node : ts_node_named_child(node, 0);
}

/// The function a definition is or holds: `const boot = (deps: Deps) => {}`; of a member that is
/// one, its type: `load: (id: Id) => Row`. Null for any other.
TSNode held_function(TSNode definition) {
    constexpr int kDeepest = 4;
    for (int i = 0; i < kDeepest && !ts_node_is_null(definition); ++i) {
        if (!ts_node_is_null(field(definition, "parameters"))) {
            return definition;
        }
        const auto kind = type_of(definition);
        const auto next = kind == "export_statement"        ? "declaration"
                          : kind == "assignment_expression" ? "right"
                          : kind == "property_signature"    ? "type"
                                                            : "value";
        auto inner = field(definition, next);
        if (kind == "type_annotation" || kind == "parenthesized_type" ||
            (kind.ends_with("_declaration") && ts_node_is_null(inner))) { // `const`, `let`
            inner = first_child(definition);
        }
        definition = inner;
    }
    return {};
}

/// The type written for the member or the variable that `definition` is.
TSNode annotation_of(TSNode definition) {
    const auto kind = type_of(definition);
    if (kind == "lexical_declaration" || kind == "variable_declaration") {
        definition = first_child(definition);
    }
    return field(definition, "type");
}

/// `pick(name: any, h: any) { }` behind `pick(name: string, h: Handler): void;`: the body of
/// several signatures, whose own no call sees.
bool behind_signatures(TSNode definition, std::string_view source) {
    const auto kind = type_of(definition);
    if (kind != "function_declaration" && kind != "method_definition") {
        return false;
    }
    const auto declared = [](TSNode node) {
        return type_of(node) == "export_statement" ? field(node, "declaration") : node;
    };
    const auto outer = parse::parent_of(definition);
    const auto before = parse::siblings_before(
        !ts_node_is_null(outer) && type_of(outer) == "export_statement" ? outer : definition);
    const auto last = std::ranges::find_if(before.rbegin(), before.rend(),
                                           [](TSNode n) { return !ts_node_is_extra(n); });
    const auto signature = last == before.rend() ? TSNode{} : declared(*last);
    return !ts_node_is_null(signature) && type_of(signature).ends_with("_signature") &&
           parse::node_text(field(signature, "name"), source) ==
               parse::node_text(field(definition, "name"), source);
}

/// Of what no call reaches: kCalledAs a kNoFunction.
constexpr std::string_view kNothingCalls = "(:-)";

bool one_name(TSNode type) {
    constexpr std::array names{std::string_view{"type_identifier"},
                               std::string_view{"nested_type_identifier"},
                               std::string_view{"predefined_type"},
                               std::string_view{"generic_type"}, std::string_view{"array_type"}};
    return std::ranges::find(names, type_of(type)) != names.end();
}

/// Types as far as one name says whose members a value of one has.
class Spelling {
public:
    /// As seen from `node`, in all the type parameters around it. `at`: see
    /// typescript_parameters().
    Spelling(TSNode node, std::string_view source, std::uint32_t at) : source_(source), at_(at) {
        bool typed = false; // the type that `=` is about is known
        for (auto around = node; !ts_node_is_null(around); around = parse::parent_of(around)) {
            const auto kind = type_of(around);
            const bool type = kind == "interface_declaration" || kind == "type_alias_declaration" ||
                              kind.ends_with("class_declaration") || kind == "class";
            see(around, type && !typed);
            typed = typed || type;
        }
    }

    /// The type `node` spells, with its first argument: `Deps` of `Deps | undefined`,
    /// `Partial<Deps>`, `Array<Rule>` of `readonly Rule[]`. kNoFunction for what is none and has
    /// no such name (`string`), empty for any other: it is not told. `handed`: it is what a
    /// function is called with, where a type parameter is whatever the call makes of it.
    std::string type(TSNode node, bool handed, int depth = 0) const {
        if (ts_node_is_null(node) || depth > kDeepest) {
            return {};
        }
        constexpr std::array none{
            std::string_view{"literal_type"}, std::string_view{"template_literal_type"},
            std::string_view{"index_type_query"}, std::string_view{"tuple_type"}};
        const auto kind = type_of(node);
        if (kind == "type_annotation" || kind == "parenthesized_type" || kind == "readonly_type") {
            return type(first_child(node), handed, depth + 1);
        }
        if (kind == "type_identifier" || kind == "nested_type_identifier") {
            return named(node, handed, depth);
        }
        if (kind == "array_type") {
            const auto held = told(type(first_child(node), handed, depth + 1));
            return held.empty() ? std::string(kNoFunction) : "Array<" + held + ">";
        }
        if (kind == "generic_type") {
            return applied(node, handed, depth);
        }
        if (kind == "union_type") {
            return either(node, handed, depth);
        }
        if (kind == "function_type") {
            // `<T>(x: T) => void`: whoever is given it says what `T` is.
            const auto takes = ts_node_is_null(field(node, "type_parameters"))
                                   ? list(field(node, "parameters"), true, depth).text()
                                   : std::string{};
            return function(takes);
        }
        if (kind == "object_type") {
            const auto called = signatures(node, depth);
            return called ? function(called->text()) : in_place(node);
        }
        if (kind == "predefined_type") {
            const auto name = parse::node_text(node, source_);
            return name == "any" || name == "unknown" || name == "object"
                       ? std::string{}
                       : std::string(kNoFunction);
        }
        return std::ranges::find(none, kind) != none.end() ? std::string(kNoFunction)
                                                           : std::string{};
    }

    ParameterList list(TSNode parameters, bool handed, int depth = 0) const {
        ParameterList out;
        for (const TSNode parameter : parse::named_children(parameters)) {
            const auto name = field(parameter, "pattern");
            if (!type_of(parameter).ends_with("_parameter") || type_of(name) == "this") {
                continue; // `this: Till` is given by no call
            }
            const auto written = field(parameter, "type");
            const bool any = type_of(name) == "rest_pattern";
            const auto tuple = first_child(written);
            if (!any || type_of(tuple) != "tuple_type") {
                out.add(type(written, handed, depth + 1), any);
                continue;
            }
            spread(out, tuple, handed, depth);
        }
        return out;
    }

    /// What the call signatures among `members` take; nullopt where there is none.
    std::optional<ParameterList> signatures(TSNode members, int depth = 0) const {
        constexpr std::size_t kMost = 64;
        std::vector<ParameterList> all;
        for (const TSNode member : parse::named_children(members)) {
            if (type_of(member) != "call_signature") {
                continue;
            }
            if (all.size() == kMost) {
                return ParameterList{};
            }
            auto inside = *this;
            inside.see(member, false);
            std::ranges::rotate(inside.free_,
                                inside.free_.begin() + static_cast<std::ptrdiff_t>(free_.size()));
            all.push_back(inside.list(field(member, "parameters"), false, depth + 1));
        }
        return all.empty()       ? std::nullopt
               : all.size() == 1 ? std::optional(std::move(all.front()))
                                 : std::optional(merged(all));
    }

private:
    static constexpr int kDeepest = 12;

    /// `[Auth, ...Handler[]]`, each in its place; and what a tuple in it holds, `...[Auth, Run]`.
    void spread(ParameterList& out, TSNode tuple, bool handed, int depth) const {
        for (const TSNode each : parse::named_children(tuple)) {
            if (ts_node_is_extra(each)) {
                continue;
            }
            const bool rest = type_of(each) == "rest_type";
            const auto noted = rest ? first_child(each) : field(each, "type");
            const bool any =
                rest || type_of(field(each, "name")) == "rest_pattern"; // `...all: A[]`
            const auto inner = rest ? noted : first_child(noted);
            if (any && depth < kDeepest && type_of(inner) == "tuple_type") {
                spread(out, inner, handed, depth + 1);
                continue;
            }
            out.add(type(ts_node_is_null(noted) ? each : noted, handed, depth + 1), any);
        }
    }

    struct Free {
        std::string_view name;
        TSNode bound;
        bool given; // the first of the type around: what it is given first (kGivenArgument)
    };

    /// The type parameters of `node`, behind those that are known: they are further out.
    void see(TSNode node, bool given) {
        for (const TSNode each : parse::named_children(field(node, "type_parameters"))) {
            const auto name = field(each, "name");
            if (!ts_node_is_null(name)) {
                free_.push_back({.name = parse::node_text(name, source_),
                                 .bound = field(each, "constraint"),
                                 .given = std::exchange(given, false)});
            }
        }
    }

    std::string in_place(TSNode node) const {
        bool any = false; // `{}` and `{ [id: string]: Row }` have none to speak of
        for (const TSNode member : parse::named_children(node)) {
            any = any || type_of(member) == "property_signature" ||
                  type_of(member) == "method_signature";
        }
        const auto begin = ts_node_start_byte(node);
        return any ? spelled_in_place(std::int64_t{begin} - at_, ts_node_end_byte(node) - begin)
                   : std::string(kNoFunction);
    }

    static std::string told(const std::string& type) {
        return type == kNoFunction ? std::string{} : type;
    }

    static std::string function(const std::string& takes) {
        return takes.empty() ? takes : std::string(kFunctionType) + "<" + takes + ">";
    }

    std::string named(TSNode node, bool handed, int depth) const {
        std::string name(parse::node_text(node, source_));
        std::erase_if(name, [](unsigned char c) { return std::isspace(c) != 0; });
        const auto free = std::ranges::find(free_, name, &Free::name);
        if (free == free_.end()) {
            return name;
        }
        if (free->given && (handed || ts_node_is_null(free->bound))) {
            return std::string(kGivenArgument);
        }
        if (ts_node_is_null(free->bound)) {
            return {};
        }
        Spelling outside(source_, at_); // `T extends Tool`: another of them there is not told
        std::ranges::transform(free_, std::back_inserter(outside.free_), [](Free each) {
            return Free{.name = each.name, .bound = {}, .given = false};
        });
        auto bound = outside.type(first_child(free->bound), handed, depth + 1);
        return handed ? std::string(bound == kNoFunction ? bound : std::string{}) : bound;
    }

    std::string applied(TSNode node, bool handed, int depth) const {
        std::string out(parse::node_text(field(node, "name"), source_));
        std::erase_if(out, [](unsigned char c) { return std::isspace(c) != 0; });
        // What the library's may hand on (extract::Wrapped): of `Map<Key, Row>` not told, for
        // which of the two that is, the plugin's rules say.
        std::string first;
        bool said = true;
        std::size_t place = 0;
        for (const TSNode argument : parse::named_children(field(node, "type_arguments"))) {
            if (ts_node_is_extra(argument)) {
                continue;
            }
            auto spelled = told(type(argument, handed, depth + 1));
            said = said && spelled.empty() == (place != 0);
            first = place++ == 0 ? std::move(spelled) : first;
        }
        return said && !first.empty() ? out + "<" + first + ">" : out;
    }

    std::string either(TSNode node, bool handed, int depth) const {
        constexpr std::size_t kMost = 64;
        std::vector<std::string> said;
        while (type_of(node) == "union_type") { // left to right, two at a time
            TSNode left{};
            for (const TSNode part : parse::named_children(node)) {
                if (ts_node_is_extra(part)) {
                    continue;
                }
                if (ts_node_is_null(left)) {
                    left = part;
                } else {
                    add_part(said, part, handed, depth);
                }
            }
            node = left;
            if (said.size() > kMost) {
                return {};
            }
        }
        add_part(said, node, handed, depth);
        std::ranges::reverse(said);
        return one_of(said);
    }

    void add_part(std::vector<std::string>& said, TSNode part, bool handed, int depth) const {
        const auto text =
            ts_node_is_null(part) ? std::string_view{} : parse::node_text(part, source_);
        if (text != "undefined" && text != "null") {
            said.push_back(type(part, handed, depth + 1));
        }
    }

    Spelling(std::string_view source, std::uint32_t at) : source_(source), at_(at) {}

    std::string_view source_;
    std::uint32_t at_;
    std::vector<Free> free_; // the innermost first
};

std::string listed(const std::string& takes) {
    return takes.empty() ? takes : "(" + takes + ")";
}

/// Defs::parameters of what is a `type`. `named`: also where that is another name, `(:Handler)`,
/// which else the definition's own type or bases say.
std::string called_as(const std::string& type, bool named) {
    const auto [name, inner] = wrapped(type);
    if (name == kFunctionType) {
        return listed(std::string(inner));
    }
    const bool told = !type.empty() && type != kNoFunction && type != kGivenArgument;
    return told && (named || name == kOneOf) ? std::string(kCalledAs) + type + ")" : std::string{};
}

/// The names of what a value of `type` is, or is one of: `Open` and `Wide` of `Open & Wide<Row>`.
void each_name(const Spelling& spelling, TSNode type, std::vector<std::string>& out,
               int depth = 0) {
    constexpr std::size_t kMost = 16;
    const auto kind = type_of(type);
    if (depth > static_cast<int>(kMost) || out.size() == kMost) {
        return;
    }
    if (kind == "generic_type") {
        each_name(spelling, field(type, "name"), out, depth + 1);
    } else if (kind == "union_type" || kind == "intersection_type" ||
               kind == "parenthesized_type") {
        for (const TSNode part : parse::named_children(type)) {
            each_name(spelling, part, out, depth + 1);
        }
    } else if (kind == "type_identifier" || kind == "nested_type_identifier") {
        auto name = spelling.type(type, false);
        const bool word = !name.empty() && name != kNoFunction && name != kGivenArgument &&
                          name.find_first_of("<|{(:") == std::string::npos;
        if (word && std::ranges::find(out, name) == out.end()) {
            out.push_back(std::move(name));
        }
    }
}

} // namespace

std::string typescript_guard(TSNode definition, std::string_view source) {
    if (type_of(definition) == "export_statement") {
        definition = field(definition, "declaration");
    }
    const auto function = held_function(definition);
    auto said = field(function, "return_type");
    while (type_of(said) == "type_predicate_annotation" || type_of(said) == "asserts_annotation" ||
           type_of(said) == "asserts") {
        said = first_child(said);
    }
    if (type_of(said) != "type_predicate") {
        return {};
    }
    std::vector<std::string> names;
    each_name(Spelling(function, source, 0), field(said, "type"), names);
    std::string out;
    for (const auto& name : names) {
        out += (out.empty() ? "" : ",") + name;
    }
    const bool of_this = type_of(field(said, "name")) == "this";
    return out.empty() ? out
                       : std::string(kTellsType) + std::string(of_this ? kTellsOfThis : "") + out;
}

std::string typescript_typeof(TSNode definition, std::string_view source) {
    if (type_of(definition) == "export_statement") {
        definition = field(definition, "declaration");
    }
    const auto type =
        type_of(definition) == "type_alias_declaration" ? field(definition, "value") : TSNode{};
    const auto name = type_of(type) == "type_query" ? first_child(type) : TSNode{};
    return type_of(name) == "identifier"
               ? std::string(parse::node_text(name, source)).append(" ").append(kClassItself)
               : std::string{};
}

std::string typescript_parameters(TSNode definition, std::string_view source, std::uint32_t at) {
    if (type_of(definition) == "export_statement") {
        definition = field(definition, "declaration");
    }
    if (ts_node_is_null(definition)) {
        return {};
    }
    const auto kind = type_of(definition);
    if (kind == "interface_declaration") {
        const auto takes = Spelling(definition, source, at).signatures(field(definition, "body"));
        return takes ? listed(takes->text()) : std::string{};
    }
    if (kind == "type_alias_declaration") {
        const auto type = Spelling(definition, source, at).type(field(definition, "value"), false);
        const bool shape = type == kNoFunction || type.starts_with(kInPlace);
        return shape ? std::string(kNothingCalls) : called_as(type, type.ends_with('>'));
    }
    if (behind_signatures(definition, source)) {
        return std::string(kNothingCalls);
    }
    const auto function = held_function(definition);
    if (!ts_node_is_null(function)) {
        const auto takes =
            Spelling(function, source, at).list(field(function, "parameters"), false);
        if (const auto text = takes.text(); !text.empty()) {
            return listed(text);
        }
    }
    // `on?: Handler | ((e: Change) => void)`, and `const on: Subscribe = (each) => {}`.
    const auto written = annotation_of(definition);
    const bool held = !ts_node_is_null(function);
    if (ts_node_is_null(written) || (!held && one_name(first_child(written)))) {
        return {}; // of most members its Defs::type says all
    }
    return called_as(Spelling(definition, source, at).type(written, false), held);
}

} // namespace ulsp::analysis::extract::detail
