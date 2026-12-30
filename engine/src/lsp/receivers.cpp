#include "lsp/receivers.hpp"

#include "analysis/extract/type_hints.hpp"
#include "index/place_verdict.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <utility>

namespace ulsp::lsp::detail {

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

} // namespace

bool own_word(std::string_view word, std::string_view language) {
    return word == "self"   ? says_self(language) || language == "php"
           : word == "this" ? !says_self(language)
                            : word == "$this" || word == "@" || word == "Self" || word == "static";
}

Receiver Reader::receiver() {
    const auto text = facts_.str(facts_.refs.receiver[ref_]);
    const auto type = analysis::extract::held(facts_.str(facts_.refs.receiver_type[ref_])).type;
    const auto enclosing = Owners::around(owners_.here(), facts_.refs.enclosing[ref_]);
    if (own_word(text, facts_.language)) {
        return enclosing ? of(*enclosing, !in_static() && text != "Self" && text != "static")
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

std::optional<Declared> Reader::member(const Receiver& on, std::string_view name) {
    std::vector<Declared> level = on.types;
    for (int depth = 0; depth < 32 && !level.empty(); ++depth) {
        std::vector<Declared> found;
        std::vector<Declared> next;
        for (const auto& type : level) {
            std::ranges::copy_if(owners_.members(type), std::back_inserter(found),
                                 [&](const Declared& m) { return m.name() == name; });
            std::ranges::move(owners_.bases(type), std::back_inserter(next));
        }
        if (!found.empty()) {
            return found.size() == 1 ? std::optional(std::move(found.front())) : std::nullopt;
        }
        level = std::move(next);
    }
    return std::nullopt;
}

bool Reader::in_static() const {
    const auto def = facts_.refs.enclosing[ref_];
    return def != kNone && (facts_.defs.modifiers[def] & analysis::extract::modifier::static_) != 0;
}

bool Reader::variable(std::string_view name) const {
    const auto* names = owners_.here().view->names({});
    const auto* local = names == nullptr ? nullptr : names->index().definition(name, at_);
    return local != nullptr && !names->index().scopes()[local->scope].file_scope;
}

analysis::extract::VisibleBinding Reader::binding(std::string_view name) const {
    std::vector<std::uint32_t> rows;
    for (std::uint32_t b = 0; b < facts_.bindings.size(); ++b) {
        if (facts_.str(facts_.bindings.name[b]) == name) {
            rows.push_back(b);
        }
    }
    return facts_.binding_at(rows, facts_.refs.enclosing[ref_], at_);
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

std::vector<Declared> types_called_on(Asked& ask, const Cursor& cursor) {
    if (cursor.kind != Cursor::Kind::reference || ask.view->language() == nullptr ||
        ask.facts.refs.receiver[cursor.index].length == 0) {
        return {};
    }
    return Reader(ask.service, ask.view, cursor.index, ask.ctx, ask.stop).receiver().types;
}

} // namespace ulsp::lsp::detail
