// What a macro is given: tokens, which the grammar reads no further. In `assert_eq!(r.grade(), 1)`
// they are expressions all the same (extract::rust_expression_macro), so `r` is the `r` around the
// macro, unless the tokens bind one of their own (`|r| ..`, `Some(r) => ..`).
#include "../extract/rust_macro_items.hpp"
#include "../extract/rust_tokens.hpp"
#include "analysis/extract/rust_macro_names.hpp"
#include "generator.hpp"

#include <algorithm>
#include <initializer_list>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::analysis::types::detail {
namespace {

bool one_of(std::string_view token, std::initializer_list<std::string_view> all) {
    return std::ranges::find(all, token) != all.end();
}

} // namespace

class MacroTokens {
public:
    /// `own`: the names the tokens bind, which are not those around the macro.
    MacroTokens(Generator& gen, std::unordered_set<std::string_view> own)
        : gen_(gen), own_(std::move(own)) {}

    /// The uses, in the tokens of `tree`, of variables around the macro.
    void read(TSNode tree, int depth);
    /// What the pattern of a `matches!` binds, into `own`.
    void bind_pattern(TSNode tree);

private:
    /// `r.near()?.total` from token `at` on, which it moves behind the chain.
    TermId chain(std::span<const Child> tokens, std::size_t& at, int depth);

    Generator& gen_;
    std::unordered_set<std::string_view> own_;
};

TermId MacroTokens::chain(std::span<const Child> tokens, std::size_t& at, int depth) {
    auto type = gen_.expr(tokens[at].node, depth + 1);
    const auto token = [&](std::size_t i) {
        return i < tokens.size() ? gen_.text(tokens[i].node) : std::string_view{};
    };
    for (++at; at < tokens.size();) {
        const auto here = tokens[at].node;
        const auto next = at + 1 < tokens.size() ? tokens[at + 1].node : TSNode{};
        if (token(at) == "?") {
            type = gen_.unwrap(type, "?", here);
            ++at;
        } else if (token(at).starts_with('[')) {
            const bool part = std::ranges::any_of(gen_.all(here), [this](const Child& c) {
                return gen_.text(c.node).starts_with("..");
            });
            type = part ? type : gen_.element_of(type, here, kIndexStep); // `rows[1..]`: rows
            ++at;
        } else if (token(at) == "." && token(at + 1) == "await") {
            type = gen_.unwrap(type, "await", next);
            at += 2;
        } else if (token(at) == "." && std::string_view(ts_node_type(next)) == "identifier") {
            const auto arguments = token(at + 2);
            if (!arguments.starts_with('(')) {
                type = gen_.read_member(type, next, next, true);
                at += 2;
                continue;
            }
            const bool same = arguments == "()" &&
                              std::ranges::find(gen_.rules_.returns_receiver, token(at + 1)) !=
                                  gen_.rules_.returns_receiver.end();
            const auto method = gen_.read_member(type, next, next, false, same);
            const auto out = gen_.store_.fresh_var(gen_.solver_.level());
            gen_.solver_.called_on(gen_.solver_.add_call(method, {}, out, gen_.why(next, "call")),
                                   type);
            type = out;
            at += 3;
        } else {
            break;
        }
    }
    return type;
}

void MacroTokens::read(TSNode tree, int depth) {
    if (gen_.too_deep(depth) || gen_.cancelled()) {
        gen_.incomplete_ = true;
        return;
    }
    std::vector<Child> tokens; // without the comments
    for (const auto& c : gen_.all(tree)) {
        if (!ts_node_is_extra(c.node)) {
            tokens.push_back(c);
        }
    }
    const auto before = [&](std::size_t i, std::size_t back) {
        return i < back ? std::string_view{} : gen_.text(tokens[i - back].node);
    };
    for (std::size_t i = 0; i < tokens.size(); ++i) {
        const auto token = tokens[i].node;
        if (std::string_view(ts_node_type(token)) != "token_tree") {
            continue;
        }
        // `a && !(r.ok())`: a `!` behind no name is a "not".
        const bool macro = before(i, 1) == "!" && i > 1 &&
                           std::string_view(ts_node_type(tokens[i - 2].node)) == "identifier";
        if (macro && !extract::rust_expression_macro(before(i, 2))) {
            continue;
        }
        if (macro && before(i, 2).ends_with("matches")) {
            bind_pattern(token);
        }
        read(token, depth + 1);
    }
    for (std::size_t i = 0; i < tokens.size();) {
        const auto name = gen_.text(tokens[i].node);
        const auto* r = gen_.rule(tokens[i].node);
        const auto next =
            i + 1 < tokens.size() ? gen_.text(tokens[i + 1].node) : std::string_view{};
        const bool self = r != nullptr && r->role == Role::self;
        const bool variable = r != nullptr && r->role == Role::identifier && !own_.contains(name) &&
                              gen_.lookup(name) != nullptr;
        if ((self || variable) && !one_of(before(i, 1), {".", "::", "'", "$", "#"}) &&
            (one_of(next, {".", "?"}) || next.starts_with('['))) {
            (void)chain(tokens, i, depth);
        } else {
            ++i;
        }
    }
}

void MacroTokens::bind_pattern(TSNode tree) {
    // `matches!(row, Some(r) if r.grade() > 1)`
    bool pattern = false;
    for (const auto& c : gen_.all(tree)) {
        pattern = (pattern || gen_.text(c.node) == ",") && gen_.text(c.node) != "if";
        std::vector<TSNode> pending = pattern ? std::vector{c.node} : std::vector<TSNode>{};
        while (!pending.empty() && !gen_.cancelled()) {
            const auto n = pending.back();
            pending.pop_back();
            const auto inner = gen_.named(n);
            pending.insert(pending.end(), inner.begin(), inner.end());
            own_.insert(gen_.text(n));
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
    MacroTokens tokens(*this, extract::detail::rust_token_bindings(given, source_));
    if (name.ends_with("matches")) {
        tokens.bind_pattern(given);
    }
    tokens.read(given, depth + 1);
}

} // namespace ulsp::analysis::types::detail
