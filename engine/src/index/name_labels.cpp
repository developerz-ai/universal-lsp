// Swift's labels are part of a method's name: `buffer(string:)` and `buffer(capacity:)` are two,
// and what a call writes before its arguments says which of them it means. Where that does not,
// a literal may: `open("x")` is no `open(_ n: Int)`.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <functional>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::names_type;
using analysis::graph::NodeKind;
using analysis::parse::type_of;

/// The child of `node` that the grammar calls `type`; null of null, and where there is none.
TSNode part(TSNode node, std::string_view type) {
    if (ts_node_is_null(node)) {
        return node;
    }
    for (const TSNode child : analysis::parse::named_children(node)) {
        if (type_of(child) == type) {
            return child;
        }
    }
    return {};
}

/// Whether `literal`, as the grammar calls it, makes no `type`: told of the plain types of the
/// standard library alone, for another may be made of any.
bool never_of(std::string_view literal, std::string_view type) {
    constexpr std::array<std::string_view, 10> wholes{
        "Int", "Int8", "Int16", "Int32", "Int64", "UInt", "UInt8", "UInt16", "UInt32", "UInt64"};
    const bool whole = std::ranges::find(wholes, type) != wholes.end();
    const bool number = whole || type == "Double" || type == "Float" || type == "CGFloat";
    const bool text = type == "String" || type == "Character";
    if (literal.ends_with("string_literal")) {
        return number || type == "Bool";
    }
    if (literal == "boolean_literal") {
        return number || text;
    }
    const bool fraction = literal == "real_literal";
    return (fraction && whole) ||
           ((fraction || literal == "integer_literal") && (text || type == "Bool"));
}

/// A parameter of `(a:Int,_:Int...)`.
struct Parameter {
    std::string_view label;
    std::string_view type; // of an optional the one it may hold; empty: one that is defined here
    bool several = false;

    bool may_be(const SwiftArgument& argument) const {
        return label == (argument.label.empty() ? std::string_view("_") : argument.label) &&
               !never_of(argument.literal, type);
    }
};

/// Whether a call that gives `given` may be one of a method that takes `parameters`. One that is
/// left out may have a default, or be the closure behind the call. `defined`: whether a type of
/// that name is, for that one hides the standard library's.
bool may_take(std::string_view parameters, const std::vector<SwiftArgument>& given,
              const std::function<bool(std::string_view)>& defined) {
    std::vector<Parameter> takes;
    std::size_t begin = 1;
    int depth = 0;
    for (std::size_t i = 1; i < parameters.size(); ++i) {
        const char c = parameters[i];
        if (depth == 0 && (c == ',' || i + 1 == parameters.size())) {
            auto one = parameters.substr(begin, i - begin);
            const bool several = one.ends_with("...");
            one.remove_suffix(several ? 3 : 0);
            const auto label = one.substr(0, one.find(':'));
            auto type = one.substr(std::min(label.size() + 1, one.size()));
            while (type.ends_with('?') || type.ends_with('!')) {
                type.remove_suffix(1);
            }
            takes.push_back({label, defined(type) ? std::string_view{} : type, several});
            begin = i + 1;
        }
        const bool closes = c == ')' || c == ']' || (c == '>' && parameters[i - 1] != '-');
        depth += c == '(' || c == '[' || c == '<' ? 1 : closes ? -1 : 0;
    }
    auto at = takes.begin();
    for (const SwiftArgument& argument : given) {
        if (argument.label.empty() && at != takes.begin() && std::prev(at)->several &&
            !never_of(argument.literal, std::prev(at)->type)) {
            continue; // one more of `Int...`
        }
        at = std::find_if(at, takes.end(),
                          [&](const Parameter& parameter) { return parameter.may_be(argument); });
        if (at == takes.end()) {
            return false;
        }
        ++at;
    }
    return true;
}

} // namespace

std::optional<std::vector<SwiftArgument>> NameSyntax::given(std::uint32_t begin,
                                                            std::uint32_t end) {
    const Tree* tree = covering(begin);
    if (tree == nullptr || !tree->tree) {
        return std::nullopt;
    }
    auto call = ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), begin, end);
    while (!ts_node_is_null(call) && ts_node_end_byte(call) == end) {
        call = analysis::parse::parent_of(call); // `open`, `.open`, `till.open`
    }
    const auto list = type_of(call) == "call_expression"
                          ? part(part(call, "call_suffix"), "value_arguments")
                          : TSNode{};
    if (ts_node_is_null(list) || ts_node_has_error(list)) {
        return std::nullopt;
    }
    std::vector<SwiftArgument> out;
    for (const TSNode argument : analysis::parse::named_children(list)) {
        if (type_of(argument) != "value_argument") {
            continue;
        }
        if (!ts_node_is_null(analysis::parse::field(argument, "reference_specifier"))) {
            return std::nullopt; // `till.open(string:)` names the method, and calls nothing
        }
        const auto label = analysis::parse::field(argument, "name");
        const auto value = type_of(analysis::parse::field(argument, "value"));
        out.push_back(
            {std::string(ts_node_is_null(label) ? "" : analysis::parse::node_text(label, text_)),
             value.ends_with("_literal") ? value : std::string_view{}});
    }
    // `Till.open(till)` is the method of that till, and calls nothing yet.
    const auto first = static_cast<unsigned char>(text_[ts_node_start_byte(call)]);
    if (out.size() == 1 && out.front().label.empty() && out.front().literal.empty() &&
        std::isupper(first) != 0) {
        return std::nullopt;
    }
    return out;
}

bool FileNames::other_labels(const NameSubject& subject, std::uint32_t begin) {
    if (subject.language != "swift" || !overloads(subject)) {
        return false;
    }
    const Row row = snap_.graph().ref(subject.nodes.front()).row;
    const auto parameters =
        snap_.files()[snap_.row_file(row)]->extracted->surface().parameters_of(snap_.row_def(row));
    const auto given =
        parameters.empty()
            ? std::nullopt
            : syntax().given(begin, begin + static_cast<std::uint32_t>(subject.name.size()));
    const auto& t = snap_.symbols();
    const auto defined = [&](std::string_view type) {
        return std::ranges::any_of(snap_.exact(type), [&](Row other) {
            return t.name(other) == type &&
                   (names_type(t.kind[other]) || t.kind[other] == NodeKind::type); // `typealias`
        });
    };
    return given && !may_take(parameters, *given, defined);
}

} // namespace ulsp::indexer
