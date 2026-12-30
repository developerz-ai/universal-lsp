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
#include <initializer_list>
#include <optional>
#include <unordered_map>
#include <utility>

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
    auto text = parse::node_text(receiver, source);
    text.remove_prefix(text.starts_with("::") ? 2 : 0);
    return text == "FactoryBot" || text == "FactoryGirl" || text == "Fabricate";
}

TSNode first_argument(TSNode call) {
    const auto arguments = is(call, "call") ? field(call, "arguments") : TSNode{};
    return ts_node_is_null(arguments) ? TSNode{} : ts_node_named_child(arguments, 0);
}

/// What the factory that `name` is the name of makes, a symbol or what a string holds; "" for
/// anything else.
std::string made_under(TSNode name, std::string_view source) {
    const bool symbol = is(name, "simple_symbol");
    return symbol || is(name, "string_content")
               ? std::string(kProvidedType) +
                     std::string(parse::node_text(name, source).substr(symbol ? 1 : 0)) + "()"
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

/// The factory whose name `call` gives first. The libraries look one up by its symbol, and take a
/// string for that: read where they are called for certain, `FactoryBot.create('till')`, for a
/// `create('till')` on nothing is most likely another method.
TSNode asked_first(TSNode call, std::string_view source) {
    const auto name = first_argument(call);
    const auto text = is(name, "string") ? called(name) : TSNode{};
    if (ts_node_is_null(text)) {
        return name;
    }
    const bool theirs = !ts_node_is_null(field(call, "receiver")) ||
                        parse::node_text(field(call, "method"), source) == "Fabricate";
    const bool word = std::ranges::all_of(parse::node_text(text, source), [](char c) {
        return c == '_' || std::isalnum(static_cast<unsigned char>(c)) != 0;
    });
    return theirs && word ? text : name;
}

/// What the options of a call are in the end: of a key that is given twice Ruby keeps the last, and
/// `**options` may have another for each that stands before it.
struct Options {
    std::unordered_map<std::string_view, TSNode> last;
    bool open = false; // what is not among them may be said all the same

    /// What the first of `keys` is given that is among them; a null node where none is.
    TSNode of(std::initializer_list<std::string_view> keys) const {
        for (const auto key : keys) {
            if (const auto found = last.find(key); found != last.end()) {
                return found->second;
            }
        }
        return {};
    }
};

Options options_of(TSNode call, std::string_view source) {
    Options out;
    const auto name = first_argument(call);
    const bool traits = !defines_factory(call, source); // `association :till, :open, *more`
    for (const TSNode argument : parse::named_children(field(call, "arguments"))) {
        if (is(argument, "pair")) {
            const auto value = field(argument, "value"); // `parent:` alone is what is called so
            out.last[key_of(argument, source)] =
                ts_node_is_null(value) ? field(argument, "key") : value;
        } else if (is(argument, "hash_splat_argument") ||
                   (!traits && !ts_node_eq(argument, name) && !ts_node_is_extra(argument) &&
                    !is(argument, "block_argument"))) {
            out.last.clear();
            out.open = true;
        }
    }
    return out;
}

/// The factory that `call` asks for, `association :keeper, factory: :user` that of a `:user`: its
/// name, or what else stands there. A null node where that is not known.
TSNode needed(TSNode call, std::string_view source) {
    const auto options = options_of(call, source);
    const auto factory = options.of({"factory"}); // `[:user, :admin]`: with a trait
    if (ts_node_is_null(factory) && !options.open) {
        return first_argument(call);
    }
    return is_list(factory) ? ts_node_named_child(factory, 0) : factory;
}

/// What the factory with `options` is built on.
TSNode base_in(const Options& options) {
    return options.of({"parent", "from"});
}

/// The class that `options` give, whatever the factory is built on. `from: 'Till'` is one too, but
/// for a `class_name`, which goes before it.
TSNode class_in(const Options& options) {
    const auto cls = options.of({"class", "class_name"});
    const auto from = options.of({"from"});
    return ts_node_is_null(cls) && !options.open && !is(from, "simple_symbol") ? from : cls;
}

/// What `options` say that a factory makes, "" where that is not known; nullopt where they say
/// nothing of it.
std::optional<std::string> told_by(const Options& options, std::string_view source) {
    const auto cls = class_in(options);
    if (!ts_node_is_null(cls) || options.open) {
        return class_said(cls, source);
    }
    const auto base = base_in(options);
    return ts_node_is_null(base) ? std::nullopt : std::optional(made_under(base, source));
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
    if (auto told = told_by(options_of(call, source), source)) {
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
    const auto name = is(call, "call") ? asked_first(call, source) : TSNode{};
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
        const auto options = options_of(call, source_);
        const auto told = told_by(options, source_);
        if (!told && ts_node_is_null(factory_around(call, source_))) {
            name_it(name, RefContext::association, false);
        }
        const auto aliases = options.of({"aliases"});
        if (is_symbol(aliases)) {
            providers_.push_back({call, aliases, false});
        }
        for (const TSNode alias : parse::named_children(is_list(aliases) ? aliases : TSNode{})) {
            if (is_symbol(alias)) {
                providers_.push_back({call, alias, false});
            }
        }
        if (const auto base = base_in(options); is(base, "simple_symbol")) {
            name_it(base, RefContext::call, false);
        }
        if (const auto cls = class_in(options); is(cls, "string") && told != "") {
            name_it(called(cls), RefContext::association, false);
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
                       word == Word::needs ? needed(call, source_) : asked_first(call, source_);
                   is_symbol(name) || is(name, "string_content")) {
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
