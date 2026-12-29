// Swift's labels are part of a method's name: `buffer(string:)` and `buffer(capacity:)` are two,
// and what a call writes before its arguments says which of them it means.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <cctype>
#include <utility>

namespace ulsp::indexer {
namespace {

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

/// Whether a call with the labels `given` may be one of a method that takes `parameters`, as in
/// `(a:Int,_:Int...)`. One that is left out may have a default, or be the closure behind the call.
bool may_take(std::string_view parameters, const std::vector<std::string>& given) {
    std::vector<std::pair<std::string_view, bool>> takes; // a label, and whether it takes several
    std::size_t begin = 1;
    int depth = 0;
    for (std::size_t i = 1; i < parameters.size(); ++i) {
        const char c = parameters[i];
        if (depth == 0 && (c == ',' || i + 1 == parameters.size())) {
            const auto one = parameters.substr(begin, i - begin);
            takes.emplace_back(one.substr(0, one.find(':')), one.ends_with("..."));
            begin = i + 1;
        }
        const bool closes = c == ')' || c == ']' || (c == '>' && parameters[i - 1] != '-');
        depth += c == '(' || c == '[' || c == '<' ? 1 : closes ? -1 : 0;
    }
    auto at = takes.begin();
    for (const std::string& label : given) {
        if (label.empty() && at != takes.begin() && std::prev(at)->second) {
            continue; // one more of `Int...`
        }
        at = std::find_if(at, takes.end(), [&](const auto& parameter) {
            return parameter.first == (label.empty() ? std::string_view("_") : label);
        });
        if (at == takes.end()) {
            return false;
        }
        ++at;
    }
    return true;
}

} // namespace

std::optional<std::vector<std::string>> NameSyntax::labels(std::uint32_t begin, std::uint32_t end) {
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
    std::vector<std::string> out;
    for (const TSNode argument : analysis::parse::named_children(list)) {
        if (type_of(argument) != "value_argument") {
            continue;
        }
        if (!ts_node_is_null(analysis::parse::field(argument, "reference_specifier"))) {
            return std::nullopt; // `till.open(string:)` names the method, and calls nothing
        }
        const auto label = analysis::parse::field(argument, "name");
        out.emplace_back(ts_node_is_null(label) ? "" : analysis::parse::node_text(label, text_));
    }
    // `Till.open(till)` is the method of that till, and calls nothing yet.
    const auto first = static_cast<unsigned char>(text_[ts_node_start_byte(call)]);
    if (out.size() == 1 && out.front().empty() && std::isupper(first) != 0) {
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
            : syntax().labels(begin, begin + static_cast<std::uint32_t>(subject.name.size()));
    return given && !may_take(parameters, *given);
}

} // namespace ulsp::indexer
