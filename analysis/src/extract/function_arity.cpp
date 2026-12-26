#include "function_arity.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <charconv>
#include <limits>
#include <optional>
#include <string>
#include <system_error>

namespace ulsp::analysis::extract {

std::optional<Takes> takes_of(const FileFacts& facts, std::uint32_t def) {
    if (!named_by_arity(facts.language)) {
        return std::nullopt;
    }
    const auto told = facts.arguments_of(def); // `1-2`
    const auto* const end = told.data() + told.size();
    Takes out;
    const auto least = std::from_chars(told.data(), end, out.least);
    if (least.ec != std::errc{} || least.ptr == end || *least.ptr != '-') {
        return std::nullopt;
    }
    const auto most = std::from_chars(least.ptr + 1, end, out.most);
    return most.ec == std::errc{} && most.ptr == end ? std::optional(out) : std::nullopt;
}

} // namespace ulsp::analysis::extract

namespace ulsp::analysis::extract::detail {
namespace {

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

TSNode field_of(TSNode node, std::string_view field) {
    return ts_node_is_null(node)
               ? node
               : ts_node_child_by_field_name(node, field.data(),
                                             static_cast<std::uint32_t>(field.size()));
}

/// "" where there is no such field: `f(g(X))` of Erlang has a `call` in it without a `target`.
std::string_view text_of(TSNode node, std::string_view field, std::string_view source) {
    const TSNode found = field_of(node, field);
    return ts_node_is_null(found) ? std::string_view{} : parse::node_text(found, source);
}

/// The first child of that type, a token too; null when there is none.
TSNode child_of_type(TSNode node, std::string_view wanted) {
    for (const TSNode child : parse::children(node)) {
        if (type_of(child) == wanted) {
            return child;
        }
    }
    return {};
}

bool has_token(TSNode node, std::string_view token) {
    return !ts_node_is_null(child_of_type(node, token));
}

bool same(TSNode a, TSNode b) {
    return !ts_node_is_null(a) && !ts_node_is_null(b) && ts_node_eq(a, b);
}

/// What `list` holds; nullopt when one of them stands for any number, or it cannot be read.
/// `f(1, a: 2, b: 3)` passes two and `[1, a: 2, b: 3]` holds three.
std::optional<unsigned> count(TSNode list, std::string_view source) {
    if (ts_node_is_null(list) || ts_node_has_error(list)) {
        return std::nullopt;
    }
    const bool of_arguments = type_of(list) != "list";
    unsigned out = 0;
    for (const TSNode each : parse::named_children(list)) {
        const auto type = type_of(each);
        if (ts_node_is_extra(each)) {
            continue;
        }
        if (type == "call" && text_of(each, "target", source) == "unquote_splicing") {
            return std::nullopt;
        }
        if (!of_arguments && type == "binary_operator" && has_token(each, "|")) {
            return std::nullopt; // `[first | rest]`
        }
        out += !of_arguments && type == "keywords" ? ts_node_named_child_count(each) : 1U;
    }
    return out;
}

std::string elixir_takes(TSNode node, std::string_view source) {
    const TSNode call = type_of(node) == "unary_operator" ? field_of(node, "operand") : node;
    TSNode head = ts_node_named_child(child_of_type(call, "arguments"), 0);
    while (type_of(head) == "binary_operator" &&
           (has_token(head, "when") || has_token(head, "::"))) {
        head = field_of(head, "left");
    }
    if (type_of(head) == "identifier") {
        return "0-0";
    }
    if (type_of(head) != "call") {
        return {};
    }
    const TSNode list = child_of_type(head, "arguments");
    const auto counted = count(list, source);
    if (!counted) {
        return {};
    }
    const unsigned most = *counted;
    unsigned least = most;
    for (const TSNode argument : parse::named_children(list)) {
        least -= type_of(argument) == "binary_operator" && has_token(argument, "\\\\") ? 1U : 0U;
    }
    return std::to_string(least) + "-" + std::to_string(most);
}

/// `{Shop, :load, [1]}` is given to something that may put more before them. What applies them
/// itself does not, but for `Agent.get(a, Shop, :load, [1])` and `Task.async_stream(...)`.
std::optional<unsigned> applied(TSNode function, std::string_view source) {
    const TSNode around = parse::parent_of(function);
    const TSNode call = parse::parent_of(around);
    const auto by = type_of(around) == "arguments" && type_of(call) == "call"
                        ? text_of(call, "target", source)
                        : std::string_view{};
    const auto after = parse::siblings_after(function);
    const TSNode list = after.empty() ? TSNode{} : after.front();
    const bool hands_on =
        by.empty() || by.starts_with("Agent.") || by.find("stream") != std::string_view::npos;
    return hands_on || type_of(list) != "list" ? std::nullopt : count(list, source);
}

std::optional<unsigned> elixir_passes(TSNode name, std::string_view source) {
    if (type_of(name) == "atom") {
        return applied(name, source);
    }
    if (type_of(name) == "function") {
        return 1; // `<.card title="a">`: a component takes its attributes as one
    }
    if (type_of(name) == "sigil_name") {
        return 2; // the text, and the letters behind it
    }
    TSNode call = parse::parent_of(name);
    if (type_of(call) == "dot") {
        call = parse::parent_of(call);
    }
    const bool alone = type_of(call) != "call"; // `x |> load`, `&load/1`
    const TSNode whole = alone ? name : call;
    unsigned passed = 0;
    if (!alone) {
        if (const TSNode list = child_of_type(call, "arguments"); !ts_node_is_null(list)) {
            const auto written = count(list, source);
            if (!written) {
                return std::nullopt;
            }
            passed = *written;
        }
        passed += has_token(call, "do_block") ? 1U : 0U;
    }
    const TSNode around = parse::parent_of(whole);
    if (type_of(around) != "binary_operator") {
        return passed;
    }
    if (same(field_of(around, "right"), whole)) {
        // A library's `~>` may do what `|>` does.
        return has_token(around, "~>") || has_token(around, "~>>")
                   ? std::nullopt
                   : std::optional(passed + (has_token(around, "|>") ? 1U : 0U));
    }
    const TSNode capture = parse::parent_of(around);
    if (has_token(around, "/") && type_of(capture) == "unary_operator" && has_token(capture, "&")) {
        const auto digits = text_of(around, "right", source);
        const auto* end = digits.data() + digits.size();
        const auto [stopped, error] = std::from_chars(digits.data(), end, passed);
        return error == std::errc{} && stopped == end ? std::optional(passed) : std::nullopt;
    }
    return passed;
}

} // namespace

std::string function_takes(std::string_view language, DefKind kind, TSNode node,
                           std::string_view source) {
    if (language == "elixir") {
        return callable(kind) || kind == DefKind::macro ? elixir_takes(node, source)
                                                        : std::string{};
    }
    if (type_of(node) == "fun_decl") { // Erlang's
        const auto takes = count(field_of(field_of(node, "clause"), "args"), source);
        return takes ? std::to_string(*takes) + "-" + std::to_string(*takes) : std::string{};
    }
    return {};
}

std::uint8_t arguments_passed(std::string_view language, TSNode name, std::string_view source) {
    if (!named_by_arity(language)) {
        return 0;
    }
    const auto passed = language == "erlang"
                            ? count(field_of(parse::parent_of(name), "args"), source)
                            : elixir_passes(name, source);
    return passed && *passed < std::numeric_limits<std::uint8_t>::max()
               ? static_cast<std::uint8_t>(*passed + 1)
               : std::uint8_t{0};
}

} // namespace ulsp::analysis::extract::detail
