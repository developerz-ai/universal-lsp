#include "arguments.hpp"

#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

using parse::field;

TermId called_as(Solver& solver, TermId given, TSNode call, std::span<const TermId> types,
                 const Provenance& why) {
    auto& store = solver.store();
    if (!store.passed().kept()) {
        return given;
    }
    const auto out = store.fresh_var(solver.level());
    const auto reason = solver.add({.kind = ConstraintKind::equal,
                                    .a = out,
                                    .b = given,
                                    .member = 0,
                                    .first = 0,
                                    .count = 0,
                                    .why = why});
    store.passed().calls(reason, call, types);
    store.passed().gives(given, reason);
    return out;
}

std::string_view returned(TSNode function, std::string_view source) {
    return parse::node_text(field(function, "return_type"), source);
}

std::vector<std::string_view> several_signatures(std::span<const TSNode> members,
                                                 std::string_view source) {
    std::vector<std::string_view> out;
    std::string_view last;
    TSNode before{};
    for (const TSNode each : members) {
        const auto name = parse::node_text(field(each, "name"), source);
        const auto type = !name.empty() && name == last ? returned(each, source) : "";
        const auto gives = type.empty() ? type : returned(before, source);
        if (!gives.empty() && type != gives && !ts_node_is_null(field(each, "parameters")) &&
            !ts_node_is_null(field(before, "parameters"))) {
            out.push_back(name);
        }
        last = name;
        before = each;
    }
    return out;
}

bool Generator::trailing(TSNode n, const NodeRule& r, std::string_view callee, int depth) {
    const auto cut = r.arguments.find('/');
    const auto holder = part(n, std::string_view(r.arguments).substr(0, cut));
    const auto arguments = field(n, r.arguments);
    bool any = false;
    const auto walk = [&] {
        for (const auto c : named(holder)) {
            if (!ts_node_eq(c, arguments)) {
                visit(c, depth + 1);
                any = true;
            }
        }
    };
    if (std::ranges::find(rules_.rebinds_self, callee) != rules_.rebinds_self.end()) {
        on_other_self(walk);
    } else if (rules_.library_block(callee)) {
        self_.push_back(store_.unknown()); // `this`; a bare name stays the class's
        walk();
        self_.pop_back();
    } else {
        walk();
    }
    return any;
}

} // namespace ulsp::analysis::types::detail
