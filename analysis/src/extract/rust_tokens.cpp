#include "rust_tokens.hpp"

#include "analysis/extract/rust_macro_names.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

bool any_of(Text word, std::initializer_list<Text> words) {
    return std::ranges::find(words, word) != words.end();
}

bool capital(Text name) {
    return !name.empty() && name.front() >= 'A' && name.front() <= 'Z';
}

/// `Config`, where `LIMIT` is a constant.
bool type_name(Text name) {
    return capital(name) && std::ranges::any_of(name, [](char c) { return c >= 'a' && c <= 'z'; });
}

/// What the names of a token tree are: expressions, whatever a macro makes of them, or
/// an attribute's words, where only a path or a capital spells a use.
enum class Reads : std::uint8_t { expressions, tokens, attribute };

/// Brackets nested deeper, and longer turbofishes, are nobody's code: what is in them
/// is not read.
constexpr int kMaxDepth = 128;
constexpr std::size_t kMaxArguments = 64;

class Reader {
public:
    Reader(Text source, const std::function<void(const RustTokenRef&)>& use)
        : source_(source), use_(use) {}

    void read(TSNode tree, Reads reads) {
        bind(tree, 0);
        names(tree, reads, {}, 0);
    }

    std::unordered_set<Text> bindings(TSNode tree) {
        bind(tree, 0);
        return std::move(bound_);
    }

private:
    struct Token {
        TSNode node;
        Text type;
    };

    /// The tokens between the brackets of `tree`, comments left out.
    static std::vector<Token> tokens(TSNode tree) {
        std::vector<Token> out;
        for (const TSNode child : parse::children(tree)) {
            if (!ts_node_is_extra(child)) {
                out.push_back({child, ts_node_type(child)});
            }
        }
        if (out.size() < 2) {
            return {};
        }
        out.erase(out.begin());
        out.pop_back();
        return out;
    }

    Text text(TSNode node) const { return parse::node_text(node, source_); }

    bool opens(const std::vector<Token>& all, std::size_t i, char bracket) const {
        return i < all.size() && all[i].type == "token_tree" &&
               source_[ts_node_start_byte(all[i].node)] == bracket;
    }

    static Text at(const std::vector<Token>& all, std::size_t i) {
        return i < all.size() ? all[i].type : Text{};
    }

    /// Notes the names the tokens bind: `|x|`, `let x`, `for x in`, `Some(x) =>`. A
    /// variable of one is no use of anything outside, wherever it is in the tree.
    void bind(TSNode tree, int depth) {
        if (depth == kMaxDepth) {
            return;
        }
        const auto all = tokens(tree);
        std::size_t arm = 0; // where the pattern before the next `=>` starts
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto type = all[i].type;
            if (type == "let") {
                i = bind_until(all, i + 1, {"=", ":", ";"}, depth);
            } else if (type == "for") {
                i = bind_until(all, i + 1, {"in"}, depth);
            } else if (type == "|" && (i == 0 || any_of(at(all, i - 1), {",", "=", "=>", "move",
                                                                         "return", "&&", "||"}))) {
                i = bind_until(all, i + 1, {"|"}, depth);
            } else if (type == "=>") {
                // `Some(x) if x > 1 =>`, and `select!`'s `x = next() =>`.
                for (auto k = arm; k < i && !any_of(all[k].type, {"if", "="}); ++k) {
                    bind_in(all[k], depth);
                }
            }
            if (any_of(at(all, i), {",", ";", "=>"}) ||
                (i != 0 && at(all, i - 1) == "=>" && opens(all, i, '{'))) {
                arm = i + 1; // an arm that is a block needs no comma
            }
            if (i < all.size() && all[i].type == "token_tree") {
                bind(all[i].node, depth + 1);
            }
        }
    }

    /// Up to the first of `ends`, which it returns; a type after a `:` binds nothing.
    std::size_t bind_until(const std::vector<Token>& all, std::size_t i,
                           std::initializer_list<Text> ends, int depth) {
        bool in_type = false;
        for (; i < all.size() && !any_of(all[i].type, ends); ++i) {
            in_type = all[i].type == ":" || (in_type && all[i].type != ",");
            if (!in_type) {
                bind_in(all[i], depth);
            }
        }
        return i;
    }

    void bind_in(const Token& token, int depth) {
        if (token.type == "identifier" && !capital(text(token.node))) {
            bound_.insert(text(token.node));
        } else if (token.type == "token_tree" && depth < kMaxDepth) {
            for (const auto& inner : tokens(token.node)) {
                bind_in(inner, depth + 1);
            }
        }
    }

    /// Past the turbofish that starts at `i` (`::`, `<`), or `i`.
    static std::size_t past_arguments(const std::vector<Token>& all, std::size_t i) {
        if (at(all, i) != "::" || at(all, i + 1) != "<") {
            return i;
        }
        int open = 0;
        for (auto k = i + 1; k < std::min(all.size(), i + kMaxArguments); ++k) {
            open += all[k].type == "<" ? 1 : all[k].type == ">" ? -1 : all[k].type == ">>" ? -2 : 0;
            if (open <= 0) {
                return k + 1;
            }
        }
        return i;
    }

    /// `literal`: the type whose fields the tree sets, where it is a struct's.
    void names(TSNode tree, Reads reads, TSNode literal, int depth) {
        if (depth == kMaxDepth) {
            return;
        }
        const auto all = tokens(tree);
        Text path; // the first segment of the path a name is in
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto before = i == 0 ? Text{} : all[i - 1].type;
            if (all[i].type == "token_tree") {
                nested(all, i, reads, depth + 1);
                continue;
            }
            if (before != "::" && all[i].type != "::") {
                path = text(all[i].node);
            }
            if (all[i].type != "identifier") {
                continue;
            }
            const auto name = text(all[i].node);
            const auto next = past_arguments(all, i + 1);
            RustTokenRef ref{.name = all[i].node,
                             .guarded = reads != Reads::expressions && path != "$crate"};
            if (at(all, next) == "::") { // `Color` of `Color::Red`
                if (capital(name)) {
                    ref.context = RefContext::type;
                    use_(ref);
                }
                continue;
            }
            const bool in_path = before == "::";
            const bool member = before == ".";
            if (!ts_node_is_null(literal) && !member && !in_path && !capital(name) &&
                (i == 0 || before == ",") &&
                (at(all, next) == ":" || at(all, next) == "," || next == all.size())) {
                const bool shorthand = at(all, next) != ":";
                use_({.context = RefContext::write,
                      .name = all[i].node,
                      .owner = literal,
                      .also = shorthand,
                      .guarded = ref.guarded});
                if (!shorthand) {
                    continue;
                }
            }
            if (declares(before) || (!in_path && any_of(at(all, next), {":", "="}) && !member)) {
                continue; // `fn f`, `count = n`, `limit: usize`
            }
            if (at(all, next) == "!" && next + 1 < all.size() &&
                all[next + 1].type == "token_tree") {
                ref.context = RefContext::macro;
            } else if (opens(all, next, '(')) {
                ref.context = RefContext::call;
            } else if (member) {
                ref.context = at(all, next) == "=" ? RefContext::write : RefContext::read;
            } else if (opens(all, next, '{') && type_name(name)) {
                ref.context = RefContext::instantiate;
            }
            const bool bare = !in_path && !member && ref.context != RefContext::macro;
            if (bare && !capital(name) &&
                (bound_.contains(name) || reads == Reads::attribute || !variable(name))) {
                continue;
            }
            ref.maybe_local = bare && !capital(name);
            use_(ref);
        }
    }

    /// The tree at `i`: another macro's arguments, a struct literal's body, or more of
    /// the same.
    void nested(const std::vector<Token>& all, std::size_t i, Reads reads, int depth) {
        TSNode literal{};
        if (i >= 2 && all[i - 1].type == "!" && all[i - 2].type == "identifier") {
            reads = rust_expression_macro(text(all[i - 2].node)) ? reads : Reads::tokens;
        } else if (i >= 1 && opens(all, i, '{') && all[i - 1].type == "identifier" &&
                   type_name(text(all[i - 1].node)) && (i < 2 || all[i - 2].type != "::")) {
            literal = all[i - 1].node;
        }
        names(all[i].node, reads, literal, depth);
    }

    /// The keyword a name follows declares it, or it is a lifetime's.
    static bool declares(Text before) {
        return any_of(before, {"fn", "struct", "enum", "union", "trait", "mod", "type", "const",
                               "static", "let", "'"});
    }

    /// `_` binds nothing, and names nothing.
    static bool variable(Text name) { return name != "_"; }

    Text source_;
    const std::function<void(const RustTokenRef&)>& use_;
    std::unordered_set<Text> bound_;
};

} // namespace

std::unordered_set<Text> rust_token_bindings(TSNode tree, Text source) {
    const std::function<void(const RustTokenRef&)> none;
    return Reader(source, none).bindings(tree);
}

void rust_token_refs(TSNode tree, std::string_view source,
                     const std::function<void(const RustTokenRef&)>& use) {
    const auto around = parse::parent_of(tree);
    const Text holder = ts_node_is_null(around) ? Text{} : Text(ts_node_type(around));
    auto reads = holder == "attribute" ? Reads::attribute : Reads::tokens;
    if (holder == "macro_invocation") {
        auto macro = parse::field(around, "macro");
        if (Text(ts_node_type(macro)) == "scoped_identifier") {
            macro = parse::field(macro, "name");
        }
        reads = rust_expression_macro(parse::node_text(macro, source)) ? Reads::expressions : reads;
    }
    Reader(source, use).read(tree, reads);
}

} // namespace ulsp::analysis::extract::detail
