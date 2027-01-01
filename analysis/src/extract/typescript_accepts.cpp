#include "typescript_accepts.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using parse::field;
using parse::type_of;

TSNode first_child(TSNode node) {
    return ts_node_is_null(node) ? node : ts_node_named_child(node, 0);
}

/// `function pick(at: string): Row;` of `export declare function pick(at: string): Row;`.
TSNode declared(TSNode statement) {
    while (type_of(statement) == "export_statement" ||
           type_of(statement) == "ambient_declaration") {
        const auto inner = field(statement, "declaration");
        statement = ts_node_is_null(inner) ? first_child(statement) : inner;
    }
    return statement;
}

/// The statement or member that `definition` is, with the `export` and the `declare` before it.
TSNode whole(TSNode definition) {
    for (auto up = parse::parent_of(definition);
         type_of(up) == "export_statement" || type_of(up) == "ambient_declaration";
         up = parse::parent_of(up)) {
        definition = up;
    }
    return definition;
}

bool is_signature(TSNode node) {
    return type_of(node).ends_with("_signature");
}

/// The nearest of `siblings`, comments left out.
template <class Siblings>
TSNode nearest(const Siblings& siblings) {
    const auto at =
        std::ranges::find_if(siblings, [](TSNode node) { return !ts_node_is_extra(node); });
    return at == std::ranges::end(siblings) ? TSNode{} : declared(*at);
}

/// The types that a signature takes. In a `Row<T>` around it, T is told by no call.
class Accepts {
public:
    Accepts(TSNode signature, std::string_view source)
        : source_(source), signature_(signature), parameters_(field(signature, "parameters")) {
        for (const TSNode each : parse::named_children(field(signature, "type_parameters"))) {
            if (type_of(each) == "type_parameter") {
                own_.push_back(each);
            }
        }
    }

    std::string list() const {
        std::string out;
        std::size_t count = 0;
        for (const TSNode parameter : parse::named_children(parameters_)) {
            const auto kind = type_of(parameter);
            const auto name = field(parameter, "pattern");
            if (!kind.ends_with("_parameter") || type_of(name) == "this") {
                continue;
            }
            out += count == 0 ? "" : ",";
            if (++count > kMostParameters) {
                return out + std::string(kRestOf) + std::string(kNotTold);
            }
            const auto written = field(parameter, "type");
            if (type_of(name) == "rest_pattern") {
                out += kRestOf;
                out += element(first_child(written));
                continue;
            }
            const bool left_out =
                kind == "optional_parameter" || !ts_node_is_null(field(parameter, "value"));
            out += left_out ? "?" : "";
            out += ts_node_is_null(written) ? "*" : type(written);
        }
        return out;
    }

private:
    /// More than anybody writes. A union is as deep as it is long.
    static constexpr int kDeepest = 32;
    static constexpr std::size_t kMostParts = 24;
    static constexpr std::size_t kMostParameters = 16;
    static constexpr int kAnyNumber = 99; // of parameters

    /// What one more of `...names: string[]` is.
    std::string element(TSNode list) const {
        if (type_of(list) == "array_type") {
            return type(first_child(list));
        }
        if (type_of(list) == "generic_type" &&
            parse::node_text(field(list, "name"), source_) == "Array") {
            return type(first_child(field(list, "type_arguments")));
        }
        return std::string(kNotTold); // a tuple says how many too
    }

    std::string type(TSNode node, int depth = 0) const {
        std::vector<std::string> parts;
        add(parts, node, depth);
        if (parts.empty() || parts.size() > kMostParts) {
            return ".";
        }
        std::string out;
        for (const auto& part : parts) {
            out += (out.empty() ? "" : "|") + part;
        }
        return out;
    }

    void add(std::vector<std::string>& parts, TSNode node, int depth) const {
        const auto kind = type_of(node);
        if (kind == "union_type" || kind == "type_annotation" || kind == "parenthesized_type" ||
            kind == "readonly_type") {
            if (depth == kDeepest || parts.size() > kMostParts) {
                parts.assign(kMostParts + 1, "."); // more than anybody writes: not told
                return;
            }
            for (const TSNode part : parse::named_children(node)) {
                if (!ts_node_is_extra(part)) {
                    add(parts, part, depth + 1);
                }
            }
            return;
        }
        auto one = part(node, kind);
        if (std::ranges::find(parts, one) == parts.end()) {
            parts.push_back(std::move(one));
        }
    }

    std::string part(TSNode node, std::string_view kind) const {
        struct Mark {
            std::string_view name;
            std::string_view mark;
        };

        static constexpr std::array kPredefined{
            Mark{"string", "s"},  Mark{"number", "n"},    Mark{"boolean", "b"}, Mark{"any", "*"},
            Mark{"unknown", "*"}, Mark{"object", "o"},    Mark{"symbol", "i"},  Mark{"bigint", "i"},
            Mark{"void", "u"},    Mark{"undefined", "u"}, Mark{"null", "u"}};
        const auto text = parse::node_text(node, source_);
        if (kind == "predefined_type" || kind == "literal_type" || kind == "type_identifier") {
            const auto known = std::ranges::find(kPredefined, text, &Mark::name);
            if (known != kPredefined.end()) {
                return std::string(known->mark);
            }
        }
        if (kind == "literal_type") {
            return literal(first_child(node));
        }
        if (kind == "array_type" || kind == "tuple_type") {
            return "a";
        }
        if (kind == "function_type") {
            return function(node, source_);
        }
        if (kind == "generic_type") {
            const auto name = parse::node_text(field(node, "name"), source_);
            return name == "Array" || name == "ReadonlyArray" ? "a" : ".";
        }
        if (kind == "type_identifier") {
            for (const TSNode own : own_) {
                if (parse::node_text(field(own, "name"), source_) == text) {
                    return bound(own);
                }
            }
        }
        return ".";
    }

    /// What `T` of `<T extends string>` takes: any string where nothing else is a T, and what is
    /// not told where another parameter, or another bound, has a say in what it is.
    std::string bound(TSNode own) const {
        const auto name = parse::node_text(field(own, "name"), source_);
        const auto written = first_child(field(own, "constraint"));
        const auto kind = type_of(written);
        const bool plain = ts_node_is_null(written) || kind == "predefined_type";
        return !plain || uses(name) != 1 ? "." : ts_node_is_null(written) ? "*" : type(written);
    }

    /// In how many places the parameters and the bounds name the type `name`.
    std::size_t uses(std::string_view name) const {
        std::size_t count = 0;
        for (const TSNode place : {parameters_, field(signature_, "type_parameters")}) {
            const auto text = parse::node_text(place, source_);
            for (auto at = text.find(name); at != std::string_view::npos;
                 at = text.find(name, at + name.size())) {
                const auto word = [&](std::size_t i) {
                    return i < text.size() &&
                           (std::isalnum(static_cast<unsigned char>(text[i])) != 0 ||
                            text[i] == '_' || text[i] == '$');
                };
                count += word(at - 1) || word(at + name.size()) ? 0U : 1U; // 0 - 1 is past the end
            }
        }
        return count - 1; // but for where it is declared
    }

    /// How many parameters `...rest: [number, string?]` is, by its type: kAnyNumber of a list, and
    /// none where that stands somewhere else.
    static std::optional<int> rest_of(TSNode type, std::string_view source, int depth = 0) {
        while (type_of(type) == "type_annotation" || type_of(type) == "parenthesized_type" ||
               type_of(type) == "readonly_type") {
            type = first_child(type);
        }
        const auto kind = type_of(type);
        const auto name = kind == "generic_type" ? field(type, "name") : type;
        const auto named = parse::node_text(name, source);
        if (kind.empty() || kind == "array_type" || named == "any" || named == "Array" ||
            named == "ReadonlyArray") {
            return kAnyNumber;
        }
        if (kind != "tuple_type" || depth == kDeepest) {
            return std::nullopt;
        }
        int count = 0;
        for (const TSNode each : parse::named_children(type)) {
            if (ts_node_is_extra(each)) {
                continue;
            }
            const bool bare = type_of(each) == "rest_type"; // `...Row[]`, else `...all: Row[]`
            if (!bare && type_of(field(each, "name")) != "rest_pattern") {
                ++count;
                continue;
            }
            const auto more =
                rest_of(bare ? first_child(each) : field(each, "type"), source, depth + 1);
            if (!more) {
                return std::nullopt;
            }
            count = std::min(count + *more, kAnyNumber);
        }
        return count;
    }

    /// `c2` of `(row: Row, at: number) => void`, which any function takes the place of that has no
    /// more parameters and says no type of them; `c` where what it returns has to fit too, or where
    /// it does not say how many it has.
    static std::string function(TSNode type, std::string_view source) {
        constexpr std::array<std::string_view, 3> kAnything{"void", "any", "unknown"};
        const auto gives = parse::node_text(field(type, "return_type"), source);
        if (std::ranges::find(kAnything, gives) == kAnything.end()) {
            return "c";
        }
        int count = 0;
        for (const TSNode each : parse::named_children(field(type, "parameters"))) {
            const auto pattern = type_of(field(each, "pattern"));
            const bool one = type_of(each).ends_with("_parameter") && pattern != "this";
            const auto more = pattern == "rest_pattern" ? rest_of(field(each, "type"), source)
                                                        : std::optional(one ? 1 : 0);
            if (!more) {
                return "c";
            }
            count = std::min(count + *more, kAnyNumber);
        }
        return "c" + std::to_string(count);
    }

    /// `'row'`, `=` for a number, `t` and `f`: what an argument that is written out may be too.
    /// `1n` is no number, but one of `bigint`.
    std::string literal(TSNode node) const {
        const auto kind = type_of(node);
        if (kind == "string") { // `''` for one that no argument is known to be, nor `'row'` is
            const auto text = plain_text(parse::node_text(node, source_));
            return text.empty() ? "''" : text;
        }
        const bool number = kind == "number" || kind == "unary_expression"; // `-1` too
        const bool big = number && parse::node_text(node, source_).ends_with('n');
        return big                                     ? "i"
               : number                                ? "="
               : kind == "true"                        ? "t"
               : kind == "false"                       ? "f"
               : kind == "null" || kind == "undefined" ? "u"
                                                       : ".";
    }

    std::string_view source_;
    TSNode signature_;
    TSNode parameters_;
    std::vector<TSNode> own_;
};

} // namespace

std::optional<std::string> typescript_accepts(TSNode definition, std::string_view source) {
    definition = declared(definition);
    const auto name = parse::node_text(field(definition, "name"), source);
    if (!is_signature(definition) || name.empty()) {
        return std::nullopt;
    }
    const auto of_the_name = [&](TSNode other) {
        return !ts_node_is_null(field(other, "parameters")) &&
               parse::node_text(field(other, "name"), source) == name;
    };
    const auto statement = whole(definition);
    // Behind the last signature stands the function itself.
    if (!of_the_name(nearest(parse::siblings_before(statement) | std::views::reverse)) &&
        !of_the_name(nearest(parse::siblings_after(statement)))) {
        return std::nullopt;
    }
    return Accepts(definition, source).list();
}

} // namespace ulsp::analysis::extract::detail
