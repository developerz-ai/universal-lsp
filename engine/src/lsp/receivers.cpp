#include "lsp/receivers.hpp"

#include "analysis/extract/arity.hpp"
#include "analysis/extract/type_hints.hpp"
#include "index/place_verdict.hpp"
#include "lsp/import_names.hpp"
#include "lsp/imported.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {

using analysis::extract::DefKind;
using analysis::extract::RefContext;
using analysis::extract::TypeVia;

namespace {

/// The languages that call the object `self`. In them `this` is a name like any other, and `self`
/// in the others, but for `self::make()` of PHP.
bool says_self(std::string_view language) {
    constexpr std::array<std::string_view, 8> languages{"python", "ruby", "rust",     "swift",
                                                        "lua",    "luau", "gdscript", "objc"};
    return std::ranges::find(languages, language) != languages.end();
}

Receiver of(Declared type, bool instance) {
    return {{std::move(type)}, {}, instance};
}

Receiver instance_of(const Receiver& type) {
    return {type.types, {}, true};
}

/// Whether `this` is the type in the code of `def`, which may be in a member of it; nullopt: it is
/// in none.
std::optional<bool> type_is_this(const FileFacts& facts, std::uint32_t def) {
    for (; def != kNone; def = facts.defs.parent[def]) {
        if (Owners::type_kind(facts.defs.kind[def])) {
            return facts.language == "ruby" ? std::optional(true) : std::nullopt; // its body
        }
        if (analysis::extract::is_member(facts, def)) {
            return (facts.defs.modifiers[def] & analysis::extract::modifier::static_) != 0;
        }
    }
    return std::nullopt;
}

/// Whether own_word() `word` is the type wherever it stands: `self::make()` of PHP, whose object is
/// `$this`.
bool names_the_type(std::string_view word, std::string_view language) {
    return word == "Self" || word == "static" || (word == "self" && language == "php");
}

/// The binding that `name` has at byte `at`, in definition `enclosing`.
analysis::extract::VisibleBinding bound_at(const FileFacts& facts, std::string_view name,
                                           std::uint32_t enclosing, std::uint32_t at) {
    std::vector<std::uint32_t> rows;
    for (std::uint32_t b = 0; b < facts.bindings.size(); ++b) {
        if (facts.str(facts.bindings.name[b]) == name) {
            rows.push_back(b);
        }
    }
    return facts.binding_at(rows, enclosing, at);
}

/// `this` and `super`: what the code around is of, or what that is built on.
bool of_around(std::string_view word, std::string_view language) {
    return own_word(word, language) || word == "super()" || indexer::base_word(word, language);
}

} // namespace

bool own_word(std::string_view word, std::string_view language) {
    return word == "self"   ? says_self(language) || language == "php"
           : word == "this" ? !says_self(language)
                            : word == "$this" || word == "@" || word == "Self" || word == "static";
}

bool static_apart(std::string_view language) {
    return script(language) || language == "ruby" || language == "swift";
}

bool own_word_declared(const FileFacts& facts, std::string_view word, std::uint32_t enclosing,
                       std::uint32_t at) {
    const bool python = facts.language == "python" && word == "self";
    if (!python && !(script(facts.language) && word == "this")) {
        return false;
    }
    return bound_at(facts, word, enclosing, at).row ||
           (python && type_is_this(facts, enclosing).value_or(false));
}

bool of_an_instance(const FileFacts& facts, std::uint32_t def) {
    const auto& defs = facts.defs;
    const auto parent = defs.parent[def];
    // `class << self` of Ruby, and what a gem extends the class with, is no word of the method.
    return facts.language != "ruby" && analysis::extract::is_member(facts, def) &&
           defs.kind[def] != DefKind::constant && parent != kNone &&
           defs.kind[parent] == DefKind::class_ &&
           (defs.modifiers[def] & analysis::extract::modifier::static_) == 0;
}

std::optional<bool> means_a_method(const FileFacts& facts, std::uint32_t ref) {
    if (facts.language != "java" && facts.language != "php") {
        return std::nullopt;
    }
    switch (facts.refs.context[ref]) {
    case RefContext::call:
        return true;
    case RefContext::read:
        return facts.language == "java" && facts.refs.behind_colons(ref); // `this::total`
    case RefContext::write:
        return false;
    default:
        return std::nullopt;
    }
}

bool is_as_meant(const FileFacts& facts, std::uint32_t def, std::optional<bool> method) {
    if (!method) {
        return true;
    }
    const bool callable = analysis::extract::callable(facts.defs.kind[def]);
    return callable == *method ||
           (*method && facts.language == "java" &&
            std::ranges::binary_search(facts.arity->function, def)); // of a record
}

Receiver Reader::receiver() {
    const auto text = facts_.str(facts_.refs.receiver[ref_]);
    const auto type = analysis::extract::held(facts_.str(facts_.refs.receiver_type[ref_])).type;
    const auto enclosing = Owners::around(owners_.here(), facts_.refs.enclosing[ref_]);
    if (own_word_declared(facts_, text, facts_.refs.enclosing[ref_], at_)) {
        const auto seen = binding(text);
        const auto spelled =
            seen.row ? facts_.str(facts_.bindings.type[*seen.row]) : std::string_view{};
        auto its = value(spelled, owners_.here(), enclosing);
        // `self: T` is of the class for whatever that stands for. What an import brings is not, and
        // no object stands in front of a static method.
        const bool open = seen.row && its.types.empty() && enclosing && !in_static() &&
                          !detail::binding(facts_, first_of(spelled));
        return open ? of(*enclosing, true) : its;
    }
    if (own_word(text, facts_.language)) {
        return enclosing ? of(*enclosing, !in_static() && !names_the_type(text, facts_.language))
                         : Receiver{};
    }
    if (text == "super()" || indexer::base_word(text, facts_.language)) {
        return enclosing ? Receiver{owners_.bases(*enclosing), {}, !in_static()} : Receiver{};
    }
    switch (facts_.refs.receiver_via[ref_]) {
    case TypeVia::type:
        return value(type, owners_.here(), enclosing);
    case TypeVia::call_result:
        return result(owners_.function(analysis::extract::called(type).name, owners_.here()));
    case TypeVia::member_path:
        return along(type);
    case TypeVia::none:
        break;
    }
    if (text.empty() || text == "?") {
        return {};
    }
    // A variable of the type its declaration spells, else a type or a module.
    const auto seen = binding(text);
    if (seen.row) {
        return value(facts_.str(facts_.bindings.type[*seen.row]), owners_.here(), enclosing);
    }
    if (seen.visible || variable(text)) {
        return {}; // of a type nothing says
    }
    if (auto exported = owners_.exported(text, owners_.here()); !exported.empty()) {
        return {{}, std::move(exported), false};
    }
    auto named = owners_.named(text, owners_.here());
    return named ? of(std::move(*named), false) : Receiver{};
}

Receiver Reader::result(const std::optional<Declared>& function,
                        const std::optional<Declared>& on) {
    if (!function || ++results_ > kMostResults) {
        return {};
    }
    const auto& there = *function->in.facts;
    const auto type = analysis::extract::held(there.str(there.defs.type[function->def])).type;
    return value(type, function->in, on ? on : Owners::around(function->in, function->def));
}

std::optional<Declared> Reader::member(const Receiver& on, std::string_view name,
                                       std::optional<bool> method) {
    const auto other_side = [&](const Declared& m) {
        const auto modifiers = m.in.facts->defs.modifiers[m.def];
        return ((modifiers & analysis::extract::modifier::static_) != 0) == on.instance;
    };
    std::set<std::pair<const FileFacts*, std::uint32_t>> walked;
    std::vector<Declared> level = on.types;
    std::optional<Declared> of_type; // `Red` of an enum, which no `static` marks
    while (!level.empty()) {
        std::vector<Declared> found;
        std::vector<Declared> next;
        for (const auto& type : level) {
            if (!walked.emplace(type.in.facts, type.def).second) {
                continue; // a base of two of them, or a cycle
            }
            std::ranges::copy_if(
                owners_.members(type), std::back_inserter(found), [&](const Declared& m) {
                    return m.name() == name && is_as_meant(*m.in.facts, m.def, method);
                });
            std::ranges::move(owners_.bases(type), std::back_inserter(next));
        }
        if (static_apart(facts_.language) && std::ranges::all_of(found, other_side)) {
            // `new B().run()` of a B with a `static run()` alone is its base's.
            if (found.size() == 1 && !on.instance && !of_type &&
                !of_an_instance(*found.front().in.facts, found.front().def)) {
                of_type = std::move(found.front());
            }
        } else if (!found.empty()) {
            if (static_apart(facts_.language)) {
                std::erase_if(found, other_side);
            }
            return found.size() == 1 ? std::optional(std::move(found.front())) : std::nullopt;
        }
        level = std::move(next);
    }
    return of_type;
}

bool Reader::in_static() const {
    return type_is_this(facts_, facts_.refs.enclosing[ref_]).value_or(false);
}

bool Reader::variable(std::string_view name) const {
    const auto* names = owners_.here().view->names({});
    const auto* local = names == nullptr ? nullptr : names->index().definition(name, at_);
    return local != nullptr && !names->index().scopes()[local->scope].file_scope;
}

analysis::extract::VisibleBinding Reader::binding(std::string_view name) const {
    return bound_at(facts_, name, facts_.refs.enclosing[ref_], at_);
}

Receiver Reader::value(std::string_view spelled, const Source& from,
                       const std::optional<Declared>& itself) {
    if (const auto end = std::min(spelled.find(' '), spelled.size());
        spelled.substr(0, end) == analysis::extract::kSelfType) {
        return itself ? along(spelled.substr(end), of(*itself, true)) : Receiver{};
    }
    spelled = analysis::extract::untagged(spelled);
    constexpr std::string_view kMarks = "&*?! ";
    while (!spelled.empty() && kMarks.find(spelled.front()) != std::string_view::npos) {
        spelled.remove_prefix(1);
    }
    spelled = spelled.substr(0, spelled.find_first_of("<[({&*?! |"));
    auto named = spelled.empty() || spelled == analysis::extract::kUndecided
                     ? std::nullopt
                     : owners_.named(spelled, from);
    return named ? of(std::move(*named), true) : Receiver{};
}

Receiver Reader::along(std::string_view path, std::optional<Receiver> at) {
    path.remove_prefix(at && !path.empty() ? 1 : 0); // the space before them
    while (!path.empty()) {
        const auto space = path.find(' ');
        std::string_view step = path.substr(0, space);
        path = space == std::string_view::npos ? std::string_view{} : path.substr(space + 1);
        if (step.starts_with('@') && step.size() > 1) {
            continue; // where C++ looks the base up: here, or near enough
        }
        if (!at) {
            at = base(step);
        } else if (step == analysis::extract::kClassItself) {
            at->instance = false;
        } else if (step != "*" && step != "&") {
            if (step.size() > 1 && step.starts_with('.')) {
                step.remove_prefix(1);
            }
            const bool instance = step.ends_with("()~.");
            const auto name = step.substr(0, step.find_first_of("(;~"));
            const auto found = member(*at, name);
            // `new()~.`: an instance of the class, unless it has its own `new`.
            at = found      ? result(found, at->types.front())
                 : instance ? instance_of(*at)
                            : Receiver{};
        }
        if (at->types.size() != 1) {
            return {};
        }
    }
    return at.value_or(Receiver{});
}

Receiver Reader::base(std::string_view step) {
    const auto enclosing = Owners::around(owners_.here(), facts_.refs.enclosing[ref_]);
    if (step == "this") {
        return enclosing ? of(*enclosing, true) : Receiver{};
    }
    if (step.ends_with("{}")) {
        return value(step.substr(0, step.size() - 2), owners_.here(), enclosing);
    }
    if (step.ends_with("()")) {
        return result(owners_.function(analysis::extract::called(step).name, owners_.here()));
    }
    const auto seen = binding(step);
    if (seen.row) {
        return value(facts_.str(facts_.bindings.type[*seen.row]), owners_.here(), enclosing);
    }
    return seen.visible ? Receiver{} : value(step, owners_.here(), enclosing);
}

namespace {

/// Whether the cursor is at a reference that is asked of something.
bool has_receiver(const Asked& ask, const Cursor& cursor) {
    return cursor.kind == Cursor::Kind::reference && ask.view->language() != nullptr &&
           ask.facts.refs.receiver[cursor.index].length != 0;
}

} // namespace

std::vector<Declared> types_called_on(Asked& ask, const Cursor& cursor) {
    return has_receiver(ask, cursor)
               ? Reader(ask.service, ask.view, cursor.index, ask.ctx, ask.stop).receiver().types
               : std::vector<Declared>{};
}

std::optional<bool> asked_of_instance(Asked& ask, const Cursor& cursor) {
    const FileFacts& facts = ask.facts;
    const bool asked = has_receiver(ask, cursor);
    const auto on = asked ? facts.str(facts.refs.receiver[cursor.index]) : std::string_view{};
    const bool around = of_around(on, facts.language) && !names_the_type(on, facts.language) &&
                        !own_word_declared(facts, on, cursor.enclosing, cursor.begin);
    if (!asked || around) {
        const auto type = type_is_this(facts, cursor.enclosing);
        return type ? std::optional(!*type) : std::nullopt;
    }
    const auto its = Reader(ask.service, ask.view, cursor.index, ask.ctx, ask.stop).receiver();
    return its.types.empty() ? std::nullopt : std::optional(its.instance);
}

} // namespace ulsp::lsp::detail
