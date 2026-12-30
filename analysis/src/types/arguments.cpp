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
    std::string_view gives;
    for (const TSNode each : members) {
        const bool method = !ts_node_is_null(field(each, "parameters"));
        const auto name = method ? parse::node_text(field(each, "name"), source) : "";
        const auto type = returned(each, source);
        if (!name.empty() && name == last && !type.empty() && !gives.empty() && type != gives) {
            out.push_back(name);
        }
        last = name;
        gives = type;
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
