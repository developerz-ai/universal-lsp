// What a macro is given: tokens, which the grammar reads no further. In `assert_eq!(r.grade(), 1)`
// they are expressions all the same (extract::rust_expression_macro), so `r` is the `r` around the
// macro, unless the tokens bind one of their own (`|r| ..`, `Some(r) => ..`).
#include "../extract/rust_macro_items.hpp"
#include "../extract/rust_tokens.hpp"
#include "analysis/extract/rust_macro_names.hpp"
#include "generator.hpp"

#include <algorithm>
#include <initializer_list>

namespace ulsp::analysis::types::detail {
namespace {

bool one_of(std::string_view token, std::initializer_list<std::string_view> all) {
    return std::ranges::find(all, token) != all.end();
}

} // namespace

TermId Generator::token_chain(std::span<const Child> tokens, std::size_t& at, int depth) {
    auto type = expr(tokens[at].node, depth + 1);
    const auto token = [&](std::size_t i) {
        return i < tokens.size() ? text(tokens[i].node) : std::string_view{};
    };
    for (++at; at < tokens.size();) {
        const auto here = tokens[at].node;
        const auto next = at + 1 < tokens.size() ? tokens[at + 1].node : TSNode{};
        if (token(at) == "?") {
            type = unwrap(type, "?", here);
            ++at;
        } else if (token(at).starts_with('[')) {
            const bool part = std::ranges::any_of(
                all(here), [this](const Child& c) { return text(c.node).starts_with(".."); });
            type = part ? type : element_of(type, here, kIndexStep); // `rows[1..]`: rows
            ++at;
        } else if (token(at) == "." && token(at + 1) == "await") {
            type = unwrap(type, "await", next);
            at += 2;
        } else if (token(at) == "." && std::string_view(ts_node_type(next)) == "identifier") {
            const auto arguments = token(at + 2);
            if (!arguments.starts_with('(')) {
                type = read_member(type, next, next, true);
                at += 2;
                continue;
            }
            const bool same =
                arguments == "()" && std::ranges::find(rules_.returns_receiver, token(at + 1)) !=
                                         rules_.returns_receiver.end();
            const auto method = read_member(type, next, next, false, same);
            const auto out = store_.fresh_var(solver_.level());
            solver_.called_on(solver_.add_call(method, {}, out, why(next, "call")), type);
            type = out;
            at += 3;
        } else {
            break;
        }
    }
    return type;
}

void Generator::read_tokens(TSNode tree, std::unordered_set<std::string_view>& own, int depth) {
    if (too_deep(depth) || cancelled()) {
        incomplete_ = true;
        return;
    }
    std::vector<Child> tokens; // without the comments
    for (const auto& c : all(tree)) {
        if (!ts_node_is_extra(c.node)) {
            tokens.push_back(c);
        }
    }
    const auto before = [&](std::size_t i, std::size_t back) {
        return i < back ? std::string_view{} : text(tokens[i - back].node);
    };
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto token = tokens[i].node;
        if (std::string_view(ts_node_type(token)) != "token_tree") {
            continue;
        }
        const bool macro = before(i, 1) == "!" && i > 1;
        if (macro && !extract::rust_expression_macro(before(i, 2))) {
            continue;
        }
        if (macro && before(i, 2).ends_with("matches")) {
            pattern_names(token, own);
        }
        read_tokens(token, own, depth + 1);
    }
    for (std::size_t i = 0; i < tokens.size();) {
        const auto name = text(tokens[i].node);
        const auto* r = rule(tokens[i].node);
        const auto next = i + 1 < tokens.size() ? text(tokens[i + 1].node) : std::string_view{};
        const bool self = r != nullptr && r->role == Role::self;
        const bool variable = r != nullptr && r->role == Role::identifier && !own.contains(name) &&
                              lookup(name) != nullptr;
        if ((self || variable) && !one_of(before(i, 1), {".", "::", "'", "$", "#"}) &&
            (one_of(next, {".", "?"}) || next.starts_with('['))) {
            (void)token_chain(tokens, i, depth);
        } else {
            ++i;
        }
    }
}

void Generator::pattern_names(TSNode tree, std::unordered_set<std::string_view>& own) {
    // `matches!(row, Some(r) if r.grade() > 1)`
    bool pattern = false;
    for (const auto& c : all(tree)) {
        pattern = (pattern || text(c.node) == ",") && text(c.node) != "if";
        std::vector<TSNode> pending = pattern ? std::vector{c.node} : std::vector<TSNode>{};
        while (!pending.empty() && !cancelled()) {
            const auto n = pending.back();
            pending.pop_back();
            const auto inner = named(n);
            pending.insert(pending.end(), inner.begin(), inner.end());
            own.insert(text(n));
        }
    }
}

void Generator::macro(TSNode n, const NodeRule& r, int depth) {
    for (const auto c : named(n)) {
        visit(c, depth + 1); // the names in it, for a hover
    }
    const auto path = text(field(n, r.callee));
    const auto name = path.substr(path.rfind(':') + 1); // npos + 1 is 0
    const auto given = field(n, r.arguments);
    if (ts_node_is_null(given) || !extract::rust_expression_macro(name) ||
        extract::detail::rust_may_declare(given, source_)) {
        return; // `quote! { r.grade() }`: code for another place
    }
    auto own = extract::detail::rust_token_bindings(given, source_);
    if (name.ends_with("matches")) {
        pattern_names(given, own);
    }
    read_tokens(given, own, depth + 1);
}

} // namespace ulsp::analysis::types::detail
