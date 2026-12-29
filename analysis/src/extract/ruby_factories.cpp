#include "ruby_factories.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/time_limit.hpp"
#include "associations.hpp"
#include "collector.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// The receiver of a name that is given something else than what its factory makes (kProvided).
constexpr std::string_view kNamedAlone = "?provided[]";

using parse::field;

bool is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && std::string_view(ts_node_type(node)) == type;
}

/// What a call does with the factories that its arguments name.
enum class Word : std::uint8_t {
    none,
    defines,
    part,   // of one, whose body makes more: `trait(:open) { shelf }`
    needs,  // makes one for another: `association :shelf`
    makes,  // gives an instance
    several // gives a list of them, or a hash
};

Word word_of(std::string_view method) {
    struct Known {
        std::string_view word;
        Word does;
    };

    static constexpr std::array<Known, 14> kWords{{{"factory", Word::defines},
                                                   {"Fabricator", Word::defines},
                                                   {"trait", Word::part},
                                                   {"association", Word::needs},
                                                   {"create", Word::makes},
                                                   {"build", Word::makes},
                                                   {"build_stubbed", Word::makes},
                                                   {"Fabricate", Word::makes},
                                                   {"create_list", Word::several},
                                                   {"build_list", Word::several},
                                                   {"build_stubbed_list", Word::several},
                                                   {"create_pair", Word::several},
                                                   {"build_pair", Word::several},
                                                   {"attributes_for", Word::several}}};
    const auto known = std::ranges::find(kWords, method, &Known::word);
    return known == kWords.end() ? Word::none : known->does;
}

bool defines_factory(TSNode call, std::string_view source) {
    return is(call, "call") &&
           word_of(parse::node_text(field(call, "method"), source)) == Word::defines;
}

/// Whether what `call` runs may be a method of the libraries': on nothing, or on their constants.
bool on_library(TSNode call, Word word, std::string_view source) {
    const auto receiver = field(call, "receiver");
    if (ts_node_is_null(receiver) || (word != Word::makes && word != Word::several)) {
        return ts_node_is_null(receiver);
    }
    const auto text = parse::node_text(receiver, source);
    return text == "FactoryBot" || text == "FactoryGirl" || text == "Fabricate";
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

/// The key of `pair`, an option: `class` of `class: Till` and `:class => Till`.
std::string_view key_of(TSNode pair, std::string_view source) {
    auto key = parse::node_text(field(pair, "key"), source);
    key.remove_prefix(key.starts_with(':') ? 1 : 0);
    return key;
}

bool is_symbol(TSNode node) {
    return is(node, "simple_symbol") || is(node, "bare_symbol"); // `:box`, `box` of `%i[box]`
}

bool is_list(TSNode node) {
    return is(node, "array") || is(node, "symbol_array");
}

/// What a factory is called in `node`, its first argument: a symbol, or what a string holds.
TSNode called(TSNode node) {
    const bool plain = is(node, "string") && ts_node_named_child_count(node) == 1;
    const auto text = plain ? ts_node_named_child(node, 0) : TSNode{};
    return is(node, "simple_symbol") ? node : is(text, "string_content") ? text : TSNode{};
}

/// The factory that `call` asks for, `association :keeper, factory: :user` that of a `:user`: its
/// name, or what else stands there. A null node where `**options` behind it may say another.
TSNode needed(TSNode call, std::string_view source) {
    auto out = first_argument(call);
    for (const TSNode argument : parse::named_children(field(call, "arguments"))) {
        if (is(argument, "hash_splat_argument")) {
            out = TSNode{};
        } else if (is(argument, "pair") && key_of(argument, source) == "factory") {
            const auto value = field(argument, "value"); // `[:user, :admin]`: with a trait
            out = is_list(value) ? ts_node_named_child(value, 0) : value;
        }
    }
    return out;
}

/// The options of `call` that hold whatever a `**options` gives: what stands before it may be said
/// otherwise there.
std::vector<TSNode> sure_options(TSNode call) {
    std::vector<TSNode> out;
    for (const TSNode argument : parse::named_children(field(call, "arguments"))) {
        if (is(argument, "hash_splat_argument")) {
            out.clear();
        } else if (is(argument, "pair")) {
            out.push_back(argument);
        }
    }
    return out;
}

/// What the options of factory `call` say that it makes, "" where that is not known; nullopt where
/// they say nothing of it. The last of two counts: `**options` may have another class than what
/// stands before it, and none against what stands behind.
std::optional<std::string> told_by_options(TSNode call, std::string_view source) {
    const auto name = first_argument(call);
    std::optional<std::string> cls; // whatever it is built on
    std::optional<std::string> parent;
    for (const TSNode argument : parse::named_children(field(call, "arguments"))) {
        if (ts_node_eq(argument, name) || ts_node_is_extra(argument) ||
            is(argument, "block_argument")) {
            continue;
        }
        if (!is(argument, "pair")) {
            cls = std::string{}; // `**options`
            continue;
        }
        const auto key = key_of(argument, source);
        const auto value = field(argument, "value");
        const bool symbol = is(value, "simple_symbol");
        if (key == "class" || key == "class_name" || (key == "from" && !symbol && !cls)) {
            cls = class_said(value, source);
        } else if (key == "parent" || key == "from") {
            parent = made_under(value, source);
        }
    }
    return cls ? cls : parent;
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

std::string made_by_factory(TSNode call, std::string_view source, const FactoryNames& names) {
    const auto name = first_argument(call);
    return !ts_node_is_null(name) && names.contains(name.id) ? made_under(name, source)
                                                             : std::string{};
}

void Collector::find_factories(const FileFacts& f) {
    const auto name_it = [&](TSNode name, RefContext context, bool given) {
        refs_.push_back({.context = context,
                         .name = name,
                         .provided = given,
                         .cut = {.front = is(name, "simple_symbol") ? 1U : 0U, .back = 0},
                         .receiver = given || context == RefContext::association
                                         ? std::string_view{}
                                         : kNamedAlone});
    };
    // A name alone in the body of one is what the factory of that name makes, where there is one.
    const auto read_body = [&](TSNode call) {
        const auto block = field(call, "block");
        for (const TSNode each : parse::named_children(field(block, "body"))) {
            if (is(each, "identifier")) {
                name_it(each, RefContext::call, true);
            }
        }
    };
    const auto read_factory = [&](TSNode call, TSNode name) {
        if (ts_node_is_null(name)) {
            return; // worked out: no definition
        }
        providers_.push_back({call, name, false});
        const auto told = told_by_options(call, source_);
        if (!told && ts_node_is_null(factory_around(call, source_))) {
            name_it(name, RefContext::association, false);
        }
        for (const TSNode option : sure_options(call)) {
            const auto key = key_of(option, source_);
            const auto value = field(option, "value");
            if (key == "aliases") {
                if (is_symbol(value)) {
                    providers_.push_back({call, value, false});
                }
                for (const TSNode alias :
                     parse::named_children(is_list(value) ? value : TSNode{})) {
                    if (is_symbol(alias)) {
                        providers_.push_back({call, alias, false});
                    }
                }
            } else if ((key == "parent" || key == "from") && is(value, "simple_symbol")) {
                name_it(value, RefContext::call, false);
            } else if ((key == "class" || key == "class_name" || key == "from") &&
                       is(value, "string") && told != "" && told == class_said(value, source_)) {
                name_it(called(value), RefContext::association, false);
            }
        }
        read_body(call);
    };
    std::unordered_set<const void*> read; // the name of one call may be two references
    const auto known = refs_.size();
    for (std::size_t i = 0; i < known; ++i) {
        parse::TimeLimit::check();
        const TSNode method = refs_[i].name;
        const auto word = refs_[i].context == RefContext::call
                              ? word_of(parse::node_text(method, source_))
                              : Word::none;
        const auto call = word == Word::none ? TSNode{} : parse::parent_of(method);
        if (!is(call, "call") || !ts_node_eq(field(call, "method"), method) ||
            !on_library(call, word, source_) || !read.insert(call.id).second ||
            f.quoted_at(ts_node_start_byte(call)) != kNone) {
            continue;
        }
        if (word == Word::part) {
            read_body(call);
        } else if (word == Word::defines) {
            read_factory(call, called(first_argument(call)));
        } else if (const auto name =
                       word == Word::needs ? needed(call, source_) : first_argument(call);
                   is_symbol(name)) {
            name_it(name, RefContext::call, word == Word::makes);
        }
    }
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
