#include "ruby_delegates.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::analysis::extract::detail {
namespace {

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

/// What a symbol, a string or the key of a hash spells: `cart` of `:cart`, `"cart"`, `cart:`.
std::string_view spelled(TSNode node, std::string_view source) {
    auto text = parse::node_text(node, source);
    if (type_of(node) == "string" && text.size() >= 2) {
        return text.substr(1, text.size() - 2);
    }
    if (type_of(node) == "simple_symbol") {
        text.remove_prefix(1);
    }
    return text;
}

/// `cart`, `@cart`, `Shop::Config`, or `class` for `:class` and `"self.class"`; else "".
std::string_view handed_to(TSNode node, std::string_view source) {
    const auto text = spelled(node, source);
    if (text == "self.class") {
        return text.substr(text.size() - 5);
    }
    const auto name = text.substr(text.starts_with('@') ? 1 : 0); // `@@all` is no field
    const bool word = !name.empty() && std::ranges::all_of(name, [](char c) {
        return c == '_' || c == ':' || std::isalnum(static_cast<unsigned char>(c)) != 0;
    });
    return word ? text : std::string_view{};
}

struct Around {
    TSNode call{};
    TSNode arguments{};
    TSNode pair{}; // `:total => :@cart`, `[:total, :tax] => :@cart`: the name is in its key
};

Around around(TSNode name) {
    Around out;
    auto up = parse::parent_of(name);
    if (type_of(up) == "array") {
        up = parse::parent_of(up);
    }
    if (type_of(up) == "pair") {
        out.pair = up;
        up = parse::parent_of(up);
    }
    out.arguments = up;
    out.call = ts_node_is_null(up) ? up : parse::parent_of(up);
    return out;
}

} // namespace

std::optional<RubyDelegate> ruby_delegate(TSNode name, std::string_view source) {
    const auto at = around(name);
    if (type_of(at.arguments) != "argument_list" || type_of(at.call) != "call") {
        return std::nullopt;
    }
    const auto word = parse::node_text(field(at.call, "method"), source);
    RubyDelegate out{.calls = name, .on = {}, .prefix = {}};
    if (word != "delegate" && word != "instance_delegate") { // def_delegators :@cart, :total
        const auto accessor = ts_node_named_child(at.arguments, 0);
        if (ts_node_eq(accessor, name)) {
            return std::nullopt;
        }
        out.on = handed_to(accessor, source);
        if (word.ends_with("def_delegator") || word.ends_with("def_instance_delegator")) {
            out.calls = ts_node_named_child(at.arguments, 1); // the third is what it is called here
        }
        return out;
    }
    bool rails = false; // `delegate :total, to: :cart`: the pairs are options
    for (const TSNode argument : parse::named_children(at.arguments)) {
        rails = rails || type_of(argument) == "simple_symbol";
    }
    if (!rails) {
        if (ts_node_is_null(at.pair)) {
            return std::nullopt;
        }
        out.on = handed_to(field(at.pair, "value"), source);
        return out;
    }
    if (!ts_node_is_null(at.pair)) {
        return std::nullopt; // `:to => :cart`
    }
    bool told = false;
    bool after_it = false; // `prefix: true`
    for (const TSNode argument : parse::named_children(at.arguments)) {
        if (type_of(argument) != "pair") {
            continue;
        }
        const auto key = spelled(field(argument, "key"), source);
        const auto value = field(argument, "value");
        if (key == "to") {
            told = true;
            out.on = handed_to(value, source);
        } else if (key == "private") {
            out.hidden = type_of(value) == "true";
        } else if (key == "prefix" && type_of(value) != "false" && type_of(value) != "nil") {
            after_it = type_of(value) == "true";
            out.prefix = spelled(value, source);
        }
    }
    if (after_it) {
        out.prefix = out.on;
    }
    return told ? std::optional(out) : std::nullopt;
}

std::string delegate_path(const RubyDelegate& delegate, std::string_view owner, bool on_class) {
    if (delegate.on.empty() || std::isupper(static_cast<unsigned char>(delegate.on.front())) != 0 ||
        delegate.on.front() == ':') {
        return {}; // a constant is found by its name
    }
    std::string path = "::" + std::string(owner);
    if (delegate.on == "class") {
        return on_class ? std::string{} : path + " " + std::string(kClassItself);
    }
    path += on_class ? " " + std::string(kClassItself) : "";
    return path + " " + std::string(delegate.on) + (delegate.on.front() == '@' ? "" : "()");
}

} // namespace ulsp::analysis::extract::detail
