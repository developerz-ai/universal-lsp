#include "ruby_factories.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "associations.hpp"
#include "collector.hpp"

#include <algorithm>
#include <cctype>
#include <optional>

namespace ulsp::analysis::extract::detail {
namespace {

TSNode field(TSNode node, std::string_view name) {
    return ts_node_is_null(node) ? TSNode{}
                                 : ts_node_child_by_field_name(
                                       node, name.data(), static_cast<std::uint32_t>(name.size()));
}

bool is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && std::string_view(ts_node_type(node)) == type;
}

bool defines_factory(TSNode call, std::string_view source) {
    const auto word =
        is(call, "call") ? parse::node_text(field(call, "method"), source) : std::string_view{};
    return word == "factory" || word == "Fabricator";
}

TSNode first_argument(TSNode call) {
    const auto arguments = is(call, "call") ? field(call, "arguments") : TSNode{};
    return ts_node_is_null(arguments) ? TSNode{} : ts_node_named_child(arguments, 0);
}

/// What the factory that symbol `name` is the name of makes; "" for anything else.
std::string made_under(TSNode name, std::string_view source) {
    return is(name, "simple_symbol")
               ? std::string(kProvidedType) +
                     std::string(parse::node_text(name, source).substr(1)) + "()"
               : std::string{};
}

/// The class that `class: ...` says: what Ruby reads there, a constant, or one of the top level
/// that a string names; "" for anything else.
std::string class_said(TSNode value, std::string_view source) {
    const auto text = parse::node_text(value, source);
    if (is(value, "constant") || is(value, "scope_resolution")) {
        return std::string(text);
    }
    if (!is(value, "string") || text.size() < 2) {
        return {};
    }
    auto path = text.substr(1, text.size() - 2);
    path.remove_prefix(path.starts_with("::") ? 2 : 0);
    const bool constant =
        !path.empty() && std::isupper(static_cast<unsigned char>(path.front())) != 0 &&
        std::ranges::all_of(path, [](char c) {
            return c == '_' || c == ':' || std::isalnum(static_cast<unsigned char>(c)) != 0;
        });
    return constant ? "::" + std::string(path) : std::string{};
}

/// What the options of factory `call` say that it makes, "" where that is not known; nullopt where
/// they say nothing of it.
std::optional<std::string> told_by_options(TSNode call, std::string_view source) {
    const auto name = first_argument(call);
    std::optional<std::string> parent;
    for (const TSNode argument : parse::named_children(field(call, "arguments"))) {
        if (ts_node_eq(argument, name) || ts_node_is_extra(argument)) {
            continue;
        }
        if (!is(argument, "pair")) {
            return std::string{}; // `**options`
        }
        auto key = parse::node_text(field(argument, "key"), source);
        key.remove_prefix(key.starts_with(':') ? 1 : 0);
        const auto value = field(argument, "value");
        const bool symbol = is(value, "simple_symbol");
        if (key == "class" || key == "class_name" || (key == "from" && !symbol)) {
            return class_said(value, source); // whatever it is built on
        }
        if (key == "parent" || key == "from") {
            parent = made_under(value, source);
        }
    }
    return parent;
}

/// The factory that `call` is written in, whose class it has; or a null node.
TSNode factory_around(TSNode call, std::string_view source) {
    auto up = parse::parent_of(call);
    while (!ts_node_is_null(up) && !defines_factory(up, source)) {
        up = parse::parent_of(up);
    }
    return up;
}

} // namespace

std::string factory_makes(TSNode call, std::string_view source) {
    if (!defines_factory(call, source)) {
        return {};
    }
    if (auto told = told_by_options(call, source)) {
        return *told;
    }
    if (const auto around = factory_around(call, source); !ts_node_is_null(around)) {
        return made_under(first_argument(around), source);
    }
    const auto name = first_argument(call);
    const auto cls =
        is(name, "simple_symbol") ? associated_class(name, source, nullptr).name : std::string{};
    return cls.empty() ? cls : "::" + cls; // whatever is called so in a module is another
}

bool says_class(TSNode name, std::string_view source) {
    const auto call = parse::parent_of(parse::parent_of(name));
    return !defines_factory(call, source) ||
           (!told_by_options(call, source) && ts_node_is_null(factory_around(call, source)));
}

std::string made_by_factory(TSNode call, std::string_view source, const FactoryNames& names) {
    const auto name = first_argument(call);
    return !ts_node_is_null(name) && names.contains(name.id) ? made_under(name, source)
                                                             : std::string{};
}

FactoryNames Collector::factory_names() const {
    FactoryNames out;
    for (const RawRef& r : refs_) {
        if (r.provided) {
            out.insert(r.name.id);
        }
    }
    return out;
}

} // namespace ulsp::analysis::extract::detail
