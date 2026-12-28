#include "typescript_signatures.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"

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

// Tree-sitter reads through a null node, and any part is one where the code has none, or is half
// typed: these two ask, and nothing else here reads a node's parts but parse::named_children.
TSNode field(TSNode node, std::string_view name) {
    return ts_node_is_null(node) ? node
                                 : ts_node_child_by_field_name(
                                       node, name.data(), static_cast<std::uint32_t>(name.size()));
}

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

/// One of `said`, each a type as Spelling::type() has it; not told where one of them is not.
std::string one_of(std::span<const std::string> said) {
    constexpr std::size_t kMost = 8;
    std::vector<std::string_view> each;
    const auto add = [&](std::string_view type) {
        if (std::ranges::find(each, type) == each.end()) {
            each.push_back(type);
        }
    };
    for (const std::string_view type : said) {
        if (type.empty()) {
            return {};
        }
        const auto [name, parts] = wrapped(type);
        if (name != kOneOf) {
            add(type);
            continue;
        }
        for (auto rest = parts; !rest.empty();) {
            const auto end = first_step(rest);
            add(rest.substr(0, end));
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
    }
    if (each.size() > 1) { // which of several is written in place, nobody asks
        for (const auto type : std::exchange(each, {})) {
            add(type.starts_with(kInPlace) ? kNoFunction : type);
        }
    }
    if (each.size() < 2 || each.size() > kMost) {
        return each.size() == 1 ? std::string(each.front()) : std::string{};
    }
    std::string out(kOneOf);
    for (const auto type : each) {
        out += out.size() == kOneOf.size() ? '<' : ',';
        out += type;
    }
    return out + '>';
}

/// What a function takes.
struct List {
    std::vector<std::string> places;
    /// It takes any number more, each an element of `rest`.
    bool more = false;
    std::string rest;

    /// Place `at` as one_of() reads it; nullopt: there is none.
    std::optional<std::string> place(std::size_t at) const {
        if (at < places.size()) {
            return places[at];
        }
        const auto [name, element] = wrapped(rest);
        return !more             ? std::nullopt
               : name == "Array" ? std::optional(std::string(element))
                                 : std::optional(std::string{});
    }

    /// `Deps,,...Array<Rule>`; empty where nothing is told.
    std::string text() const {
        std::string out;
        bool said = false;
        for (std::size_t i = 0; i < places.size(); ++i) {
            out += i == 0 ? "" : ",";
            if (places[i] != kNoFunction) {
                out += places[i];
                said = said || !places[i].empty();
            }
        }
        if (more) {
            const bool told = !rest.empty() && rest != kNoFunction;
            out += places.empty() ? "" : ",";
            out += kRestOf;
            out += told ? rest : std::string{};
            said = said || told;
        }
        return said ? out : std::string{};
    }
};

/// What several signatures take: in each place what any of them does.
List merged(const std::vector<List>& all) {
    List out;
    std::size_t longest = 0;
    for (const auto& each : all) {
        longest = std::max(longest, each.places.size());
        out.more = out.more || each.more;
    }
    for (std::size_t at = 0; at < longest + (out.more ? 1U : 0U); ++at) {
        std::vector<std::string> said;
        for (const auto& each : all) {
            if (auto place = each.place(at)) {
                said.push_back(*std::move(place));
            }
        }
        out.places.push_back(one_of(said));
    }
    if (out.more) {
        const auto rest = std::move(out.places.back());
        out.places.pop_back();
        while (!out.places.empty() && out.places.back() == rest) {
            out.places.pop_back();
        }
        out.rest = rest.empty() ? rest : "Array<" + rest + ">";
    }
    return out;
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
        constexpr int kDeepest = 12;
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

    List list(TSNode parameters, bool handed, int depth = 0) const {
        List out;
        for (const TSNode parameter : parse::named_children(parameters)) {
            const auto name = field(parameter, "pattern");
            if (!type_of(parameter).ends_with("_parameter") || type_of(name) == "this") {
                continue; // `this: Till` is given by no call
            }
            const auto written = field(parameter, "type");
            if (type_of(name) != "rest_pattern") {
                out.places.push_back(type(written, handed, depth + 1));
                continue;
            }
            const auto rest = first_child(written);
            if (type_of(rest) != "tuple_type") {
                out.more = true;
                out.rest = type(rest, handed, depth + 1);
                continue;
            }
            for (const TSNode each : parse::named_children(rest)) { // `...both: [Auth, Handler]`
                const auto noted = field(each, "type");
                out.more = out.more || type_of(each) == "rest_type";
                out.places.push_back(
                    type(ts_node_is_null(noted) ? each : noted, handed, depth + 1));
            }
        }
        return out;
    }

    /// What the call signatures among `members` take; nullopt where there is none.
    std::optional<List> signatures(TSNode members, int depth = 0) const {
        constexpr std::size_t kMost = 64;
        std::vector<List> all;
        for (const TSNode member : parse::named_children(members)) {
            if (type_of(member) != "call_signature") {
                continue;
            }
            if (all.size() == kMost) {
                return List{};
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

    static std::string told(std::string type) { return type == kNoFunction ? std::string{} : type; }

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

} // namespace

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
