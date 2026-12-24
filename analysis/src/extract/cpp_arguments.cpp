#include "cpp_arguments.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"

namespace ulsp::analysis::extract::detail {
namespace {

CppLocals::Argument argument(TSNode node, std::string_view source) {
    for (auto at = node;; at = ts_node_named_child(at, 0)) {
        const auto kind = type_of(at);
        if (kind == "identifier") {
            return {0, "?", parse::node_text(at, source), ts_node_start_byte(at)};
        }
        if (kind == "compound_literal_expression") {
            return {0, spelled_type(field_of(at, Field::type), source)};
        }
        if (kind == "call_expression") {
            // `ns::X()`: a construction if `ns::X` proves to be a type.
            const auto callee = field_of(at, Field::function);
            return {0,
                    type_of(callee) == "qualified_identifier" ? spelled_type(callee, source) : "?"};
        }
        if (kind.ends_with("_literal") || kind == "true" || kind == "false" || kind == "null" ||
            kind == "concatenated_string" || kind == "comment") {
            return {0, {}};
        }
        if (kind != "pointer_expression" && kind != "parenthesized_expression") {
            return {0, "?"};
        }
    }
}

} // namespace

void cpp_call_arguments(TSNode call, std::string_view source, CppLocals& locals) {
    auto callee = field_of(call, Field::function);
    if (type_of(callee) == "template_function") { // `get<0>(x)`
        callee = field_of(callee, Field::name);
    }
    if (type_of(callee) != "identifier") {
        return; // only an unqualified call looks its arguments' namespaces up
    }
    const auto list = field_of(call, Field::arguments);
    for (const TSNode child : parse::named_children(list)) {
        auto found = argument(child, source);
        found.call = ts_node_start_byte(callee);
        locals.add(found);
    }
}

} // namespace ulsp::analysis::extract::detail
