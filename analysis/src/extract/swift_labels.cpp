#include "swift_labels.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "argument_counts.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using parse::field;
using parse::type_of;

/// `Till.open(till)` may be the method of that till, and gives it nothing yet.
bool may_be_of_an_instance(TSNode call, TSNode list, std::string_view source) {
    const auto only = ts_node_named_child(list, 0);
    return std::isupper(static_cast<unsigned char>(source[ts_node_start_byte(call)])) != 0 &&
           ts_node_named_child_count(list) == 1 && ts_node_is_null(field(only, "name")) &&
           !type_of(field(only, "value")).ends_with("_literal");
}

/// The argument that ends what starts at `from`: the grammar reads `read(as: Row<A, B>.self)` as
/// two comparisons, `Row < A` and `B > .self`.
std::size_t end_of(const std::vector<TSNode>& arguments, std::size_t from,
                   std::string_view source) {
    const auto compares = [&](std::size_t i, std::string_view how) {
        const auto value = field(arguments[i], "value");
        return type_of(value) == "comparison_expression" &&
               !ts_node_is_null(child_of_type(value, how));
    };
    constexpr std::size_t most = 16; // of the types that one is given
    const auto end = std::min(arguments.size(), from + most);
    for (auto i = from; compares(from, "<") && ++i < end;) {
        if (!ts_node_is_null(field(arguments[i], "name"))) {
            break;
        }
        if (compares(i, ">") &&
            parse::node_text(field(field(arguments[i], "value"), "rhs"), source).starts_with('.')) {
            return i;
        }
    }
    return from;
}

/// Adds the labels of `list`; false where it cannot be read. `names`: they name a method.
bool add_list(std::string& out, TSNode list, std::string_view source, bool& names) {
    if (ts_node_has_error(list)) {
        return false;
    }
    const auto add = [&out](std::string_view label) {
        out += out.ends_with('(') ? "" : ",";
        out += label.empty() ? "_" : label;
    };
    std::vector<TSNode> arguments;
    std::ranges::copy_if(parse::named_children(list), std::back_inserter(arguments),
                         [](TSNode part) { return type_of(part) == "value_argument"; });
    for (std::size_t i = 0; i < arguments.size(); ++i) {
        auto parts = parse::children(arguments[i]);
        bool named = false;
        for (auto it = parts.begin(); it != parts.end(); ++it) {
            const char* const of = it.field();
            if (of != nullptr && std::string_view(of) == "reference_specifier") {
                add(parse::node_text(*it, source));
                named = true;
            }
        }
        names = names || named;
        if (!named) {
            const auto label = field(arguments[i], "name");
            add(ts_node_is_null(label) ? std::string_view{} : parse::node_text(label, source));
            i = end_of(arguments, i, source);
        }
    }
    return true;
}

/// Adds the labels of the blocks in `suffix`.
void add_blocks(std::string& out, TSNode suffix, std::string_view source) {
    std::string_view label;
    for (const TSNode part : parse::named_children(suffix)) {
        if (type_of(part) == "simple_identifier") {
            label = parse::node_text(part, source);
        } else if (type_of(part) == "lambda_literal") {
            out += "{";
            out += label.empty() ? "_" : label;
            label = {};
        }
    }
}

/// The suffix of `call` that holds its blocks. In `let n = try load(url) { }` the grammar has them
/// behind a call of what `try load(url)` gives.
TSNode blocks_of(TSNode call, TSNode suffix) {
    if (ts_node_is_null(child_of_type(suffix, "value_arguments"))) {
        return suffix;
    }
    auto around = parse::parent_of(call);
    while (type_of(around) == "try_expression" || type_of(around) == "await_expression") {
        around = parse::parent_of(around);
    }
    if (type_of(around) != "call_expression" ||
        ts_node_end_byte(ts_node_child(around, 0)) != ts_node_end_byte(call)) {
        return suffix;
    }
    const auto behind = child_of_type(around, "call_suffix");
    return ts_node_is_null(child_of_type(behind, "value_arguments")) ? behind : suffix;
}

std::string labels_of(TSNode name, std::string_view source) {
    auto call = name;
    while (!ts_node_is_null(call) && ts_node_end_byte(call) == ts_node_end_byte(name)) {
        call = parse::parent_of(call); // `open`, `.open`, `till.open`
    }
    const auto suffix = child_of_type(call, "call_suffix");
    if (type_of(call) != "call_expression" || ts_node_is_null(suffix)) {
        return {};
    }
    std::string blocks;
    add_blocks(blocks, blocks_of(call, suffix), source);
    std::string out = "(";
    bool names = false;
    bool unbound = false;
    if (const auto list = child_of_type(suffix, "value_arguments"); !ts_node_is_null(list)) {
        if (!add_list(out, list, source, names)) {
            return {};
        }
        unbound = !names && blocks.empty() && may_be_of_an_instance(call, list, source);
    }
    return (names ? "=" : unbound ? "?" : "") + out + ")" + blocks;
}

} // namespace

void add_labels(FileFacts& facts, Interner& intern, TSNode name, std::string_view source) {
    if (const auto labels = labels_of(name, source); !labels.empty()) {
        auto& calls = facts.cpp.edit();
        calls.argument_call.push_back(static_cast<std::uint32_t>(facts.refs.size() - 1));
        calls.argument_type.push_back(intern(labels));
    }
}

} // namespace ulsp::analysis::extract::detail
