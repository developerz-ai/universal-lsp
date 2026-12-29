// Types spelled for people, the way each language's own tools spell them (LuaLS for Lua, RBS for
// Ruby). Unknown is spelled `unknown` in all; past a nesting depth, `…`.
#include "analysis/extract/type_hints.hpp"
#include "analysis/types/infer.hpp"

#include <algorithm>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {
namespace {

constexpr int kMaxRenderDepth = 8;
constexpr std::size_t kMaxRenderBytes = 4096;
constexpr std::size_t kNodeCost = 16;

/// What a style puts around the parts of a type.
struct Spelling {
    /// A class itself, not an instance.
    std::string_view statics_open, statics_close;
    /// Before a function's parameters, and between them and its result.
    std::string_view function_open, function_result;
    /// Around an array's element; both empty: spelled like any generic type.
    std::string_view array_open, array_close;
    std::string_view arguments_open, arguments_close;
    /// After a type that may be null; empty: spelled like any union.
    std::string_view optional = "";
    /// A function's result before its parameters, `function_result` after
    /// them (C `Store (char)`).
    bool result_first = false;
    /// A function hovered at its name, the way the language declares one: the keyword before the
    /// name (`func `) and what stands between its parameters and its result (`) -> `); without the
    /// keyword, the result comes first (`Store find(String)`). Both empty: spelled as a type.
    std::string_view named_open = "";
    std::string_view named_result = "";
};

constexpr Spelling spelling(Style style) {
    switch (style) {
    case Style::typescript:
        return {"typeof ", "", "(", ") => ", "", "[]", "<", ">"};
    case Style::lua:
        return {"", "", "fun(", "): ", "", "", "<", ">"};
    case Style::python:
        return {"type[", "]", "(", ") -> ", "", "", "[", "]"};
    case Style::ruby:
        // RBS's "any arguments": a method's parameters have no type here.
        return {"singleton(", ")", "(?", ") -> ", "", "", "[", "]"};
    case Style::go:
        return {"", "", "func(", ") ", "[]", "", "[", "]", "", false, "func ", ") "};
    case Style::java:
        return {"Class<", ">", "(", ") -> ", "", "[]", "<", ">", "", false, "", ")"};
    case Style::rust:
        return {"", "", "fn(", ") -> ", "", "", "<", ">", "", false, "fn ", ") -> "};
    case Style::csharp:
        return {"", "", "(", ") => ", "", "[]", "<", ">", "?", false, "", ")"};
    case Style::kotlin:
        return {"", "", "(", ") -> ", "", "", "<", ">", "?", false, "fun ", "): "};
    case Style::php:
        return {"", "", "(", ") -> ", "", "", "<", ">"};
    case Style::swift:
        return {"", ".Type", "(", ") -> ", "[", "]", "<", ">", "?", false, "func ", ") -> "};
    case Style::c:
        return {"", "", "(", ")", "", "[]", "<", ">", "", true, "", ")"};
    }
    return {};
}

class Renderer {
public:
    Renderer(const TypeStore& store, const Solver& solver, const TypeRules& rules)
        : store_(store), solver_(solver), ts_(rules.style == Style::typescript),
          ruby_(rules.style == Style::ruby), how_(spelling(rules.style)), array_(rules.array_type),
          nullish_(rules.nullish) {}

    std::string render(TermId type) {
        auto out = spell(type, 0);
        return exhausted_ ? "…" : std::move(out);
    }

    /// `type`, a function, as the declaration of `name`, a method of
    /// `receiver` when that is known (Go `func (Repo) Find(string) Store`).
    std::optional<std::string> declared(TermId type, std::string_view name, TermId receiver) {
        type = store_.shallow_const(type);
        if (how_.named_result.empty() || store_.term(type).kind != TermKind::function ||
            !consume(name.size())) {
            return std::nullopt;
        }
        const auto args = store_.args(type);
        std::string params;
        for (std::size_t i = 0; i + 1 < args.size() && !exhausted_; ++i) {
            params += (i == 0 ? "" : ", ") + spell(args[i], 1);
        }
        const auto result = spell(args.back(), 1);
        std::string out;
        if (how_.named_open.empty()) {
            out = result + " " + std::string(name) + "(" + params + std::string(how_.named_result);
        } else {
            out = std::string(how_.named_open);
            if (receiver != kNoId && how_.named_open == "func ") { // Go: the receiver first
                out += "(" + spell(receiver, 1) + ") ";
            }
            out += std::string(name) + "(" + params + std::string(how_.named_result) + result;
        }
        return exhausted_ ? std::nullopt : std::optional{std::move(out)};
    }

private:
    /// C's `struct store` and a typedef of it read alike: `store`.
    std::string_view shown(Sym name) const {
        return extract::untagged(store_.display_name(solver_.real(name)));
    }

    bool consume(std::size_t bytes) {
        if (exhausted_ || bytes > remaining_) {
            exhausted_ = true;
            return false;
        }
        remaining_ -= bytes;
        return true;
    }

    std::string spell(TermId t, int depth) {
        if (!consume(kNodeCost)) {
            return {};
        }
        if (depth > kMaxRenderDepth) {
            return "…";
        }
        t = store_.shallow_const(t);
        const Term& term = store_.term(t);
        if (term.kind == TermKind::prim || term.kind == TermKind::statics ||
            term.kind == TermKind::nominal) {
            if (!consume(shown(term.name).size())) {
                return {};
            }
        }
        switch (term.kind) {
        case TermKind::unknown:
        case TermKind::var:
        case TermKind::external:
        case TermKind::foreign:
            return "unknown";
        case TermKind::prim:
            return std::string(store_.name(term.name));
        case TermKind::statics:
            return std::string(how_.statics_open) + std::string(shown(term.name)) +
                   std::string(how_.statics_close);
        case TermKind::nominal:
            return nominal(t, depth);
        case TermKind::function: {
            const auto args = store_.args(t);
            std::string out(how_.function_open);
            for (std::size_t i = 0; i + 1 < args.size() && !exhausted_ && !ruby_; ++i) {
                out += (i == 0 ? "" : ", ") + spell(args[i], depth + 1);
            }
            if (how_.result_first) {
                return spell(args.back(), depth + 1) + " " + out +
                       std::string(how_.function_result);
            }
            return out + std::string(how_.function_result) + spell(args.back(), depth + 1);
        }
        case TermKind::record: {
            const auto labels = store_.labels(t);
            const auto args = store_.args(t);
            std::vector<std::pair<std::string_view, TermId>> members;
            for (std::size_t i = 0; i < labels.size(); ++i) {
                if (!consume(store_.name(labels[i]).size())) {
                    return {};
                }
                members.emplace_back(store_.name(labels[i]), args[i]);
            }
            return shape(members, depth);
        }
        case TermKind::table: {
            if (std::ranges::find(open_tables_, term.name) != open_tables_.end()) {
                return "…"; // a table that holds itself (`T.__index = T`)
            }
            open_tables_.push_back(term.name);
            std::vector<std::pair<std::string_view, TermId>> fields;
            for (const auto& [name, type] : solver_.table_fields(term.name)) {
                const auto label = store_.name(name);
                if (!consume(kNodeCost + label.size())) {
                    open_tables_.pop_back();
                    return {};
                }
                fields.emplace_back(label, type);
            }
            std::ranges::sort(fields);
            auto out = shape(fields, depth);
            open_tables_.pop_back();
            return out;
        }
        case TermKind::union_: {
            // Sorted, the null-like last: `Store | None`, `number | undefined`.
            // A function among them is parenthesized: `(() -> T)?` is a
            // callback that may be null, `() -> T?` one whose result may be.
            std::vector<std::pair<bool, std::string>> parts;
            for (const auto m : store_.args(t)) {
                auto part = spell(m, depth + 1);
                if (exhausted_) {
                    return {};
                }
                const bool null_like = std::ranges::find(nullish_, part) != nullish_.end();
                if (store_.term(store_.shallow_const(m)).kind == TermKind::function) {
                    part.insert(0, 1, '(');
                    part += ')';
                }
                parts.emplace_back(null_like, std::move(part));
            }
            std::ranges::sort(parts);
            if (parts.size() == 2 && parts.back().first && !how_.optional.empty()) {
                return parts.front().second + std::string(how_.optional);
            }
            std::string out;
            for (const auto& p : parts) {
                out += (out.empty() ? "" : " | ") + p.second;
            }
            return out;
        }
        }
        return "unknown";
    }

    std::string nominal(TermId t, int depth) {
        const Term& term = store_.term(t);
        const auto args = store_.args(t);
        std::string name(shown(term.name));
        if (name.starts_with(extract::kInPlace)) { // a type written in place: what it says
            std::vector<std::pair<std::string_view, TermId>> members;
            for (const auto& [member, type] : solver_.find_class(term.name)->members) {
                if (!consume(store_.name(member).size())) {
                    return {};
                }
                members.emplace_back(store_.name(member), type);
            }
            std::ranges::sort(members);
            return shape(members, depth);
        }
        if (args.empty()) {
            return name;
        }
        if (args.size() == 1 && store_.name(term.name) == array_ &&
            !(how_.array_open.empty() && how_.array_close.empty())) {
            auto element = spell(args[0], depth + 1);
            const auto kind = store_.term(store_.shallow_const(args[0])).kind;
            if (how_.array_open.empty() &&
                (kind == TermKind::union_ || kind == TermKind::function)) {
                element = "(" + element + ")";
            }
            return std::string(how_.array_open) + element + std::string(how_.array_close);
        }
        std::string out = name + std::string(how_.arguments_open);
        for (std::size_t i = 0; i < args.size() && !exhausted_; ++i) {
            out += (i == 0 ? "" : ", ") + spell(args[i], depth + 1);
        }
        return out + std::string(how_.arguments_close);
    }

    /// `{ at: Date; scene: Scene }`, whose names are paid for.
    std::string shape(std::span<const std::pair<std::string_view, TermId>> members, int depth) {
        const std::string_view between = ts_ ? "; " : ", ";
        std::string out;
        for (const auto& [name, type] : members) {
            out += out.empty() ? std::string_view("{ ") : between;
            out += std::string(name) + ": " + spell(type, depth + 1);
        }
        return out.empty() ? "{}" : out + " }";
    }

    const TypeStore& store_;
    const Solver& solver_;
    bool ts_;
    bool ruby_;
    Spelling how_;
    const std::string& array_;
    const std::vector<std::string>& nullish_;
    /// Tables being rendered, outermost first.
    std::vector<std::uint32_t> open_tables_;
    std::size_t remaining_ = kMaxRenderBytes;
    bool exhausted_ = false;
};

} // namespace

bool FileTypes::known(TermId type) const {
    if (exhausted()) {
        return false;
    }
    const auto kind = store_.term(store_.shallow_const(type)).kind;
    return kind != TermKind::unknown && kind != TermKind::var && kind != TermKind::external &&
           kind != TermKind::foreign;
}

std::string FileTypes::render_at(const Site& site, std::string_view source) const {
    const auto b = site.span.begin;
    const auto e = std::min<std::size_t>(site.span.end, source.size());
    if (b < e && !exhausted()) {
        TermId receiver = kNoId; // the object a member is read of, where it is known
        for (const auto& s : sites_) {
            if (s.span == site.span && s.kind == SiteKind::receiver && known(s.type)) {
                receiver = s.type;
            }
        }
        if (auto out = Renderer(store_, solver_, rules_)
                           .declared(site.type, source.substr(b, e - b), receiver)) {
            return *std::move(out);
        }
    }
    return render(site.type);
}

std::string FileTypes::render(TermId type) const {
    if (exhausted()) {
        return "unknown";
    }
    return Renderer(store_, solver_, rules_).render(type);
}

TermId FileTypes::present(TermId type) const {
    type = store_.shallow_const(type);
    if (store_.term(type).kind != TermKind::union_) {
        return type;
    }
    TermId kept = kNoId;
    for (const auto m : store_.args(type)) {
        const auto s = store_.shallow_const(m);
        const auto& t = store_.term(s);
        if (t.kind == TermKind::prim &&
            std::ranges::find(rules_.nullish, store_.name(t.name)) != rules_.nullish.end()) {
            continue;
        }
        if (kept != kNoId) {
            return type;
        }
        kept = s;
    }
    return kept == kNoId ? type : kept;
}

bool FileTypes::null_answers(TermId type) const {
    type = store_.shallow_const(type);
    if (rules_.style != Style::ruby || store_.term(type).kind != TermKind::union_) {
        return false;
    }
    return std::ranges::any_of(store_.args(type), [&](TermId m) {
        const auto& t = store_.term(store_.shallow_const(m));
        return t.kind == TermKind::prim &&
               std::ranges::find(rules_.nullish, store_.name(t.name)) != rules_.nullish.end();
    });
}

std::string FileTypes::nominal_name(TermId type) const {
    if (exhausted()) {
        return {};
    }
    const auto& t = store_.term(present(type));
    return t.kind == TermKind::nominal ? path_name(t.name) : std::string{};
}

std::string_view FileTypes::built_in(TermId type) const {
    if (exhausted() || rules_.style != Style::kotlin) {
        return {};
    }
    const auto& t = store_.term(present(type));
    const auto name = t.kind == TermKind::prim ? store_.name(t.name) : std::string_view{};
    return std::ranges::find(rules_.primitives, name) == rules_.primitives.end()
               ? std::string_view{}
               : name;
}

std::string FileTypes::argument_path(TermId type) const {
    auto path = foreign_path(type);
    if (path.empty() && !external_callee(type).empty()) {
        path = std::string(external_callee(type)) + "()";
    }
    std::ranges::replace(path, ' ', ',');
    return path;
}

std::string FileTypes::hint(TermId type, int depth) const {
    auto out = nominal_name(type);
    const auto t = present(type);
    const auto args = store_.args(t);
    constexpr int kDeepest = 4;
    if (exhausted() || rules_.wrappers.empty() || store_.term(t).kind != TermKind::nominal ||
        args.empty() || depth >= kDeepest || solver_.is_class(solver_.real(store_.term(t).name))) {
        return out;
    }
    // `[]` names no class, yet says what an array holds. Any other name may be a wrapper's by
    // an alias in another file: such a one hands on its first argument.
    const auto name = store_.display_name(store_.term(t).name);
    const auto* wrapper = rules_.wrapper(name);
    // What an `async` function gives has the one: `Coroutine[Any, Any, Row]` spells three.
    const bool own = args.size() == 1 && name == rules_.promise_type;
    const auto at = wrapper == nullptr || own ? 1U : wrapper->argument;
    if (at > args.size() || (out.empty() && name != "[]")) {
        return out;
    }
    const auto& given = store_.term(store_.shallow_const(args[at - 1]));
    if (given.kind == TermKind::nominal && solver_.is_self(given.name)) {
        return out; // a trait's `Option<Self>`: of the type it is called on, which no name says
    }
    auto inner = given.kind == TermKind::prim && store_.name(given.name) == extract::kGivenArgument
                     ? std::string(extract::kGivenArgument)
                     : hint(args[at - 1], depth + 1);
    if (inner.empty()) {
        inner = argument_path(args[at - 1]);
    }
    return inner.empty() ? out : (out.empty() ? std::string(name) : out) + "<" + inner + ">";
}

std::uint32_t FileTypes::declared_at(TermId type) const {
    const auto& t = store_.term(present(type));
    if (exhausted() || t.kind != TermKind::nominal) {
        return kNoId;
    }
    const auto klass = solver_.real(t.name);
    return store_.written_in(klass) != kNoId ? kNoId : store_.declared_at(klass);
}

std::string FileTypes::path_name(Sym name) const {
    name = solver_.is_self(name) ? solver_.real(name) : name;
    if (store_.written_in(name) != kNoId) {
        return std::string(store_.display_name(name)); // `readable` says where it means this type
    }
    // Persisted receiver facts do not carry a local type's lexical identity.
    if (store_.is_scoped(name)) {
        const auto spelled = store_.display_name(name);
        return std::string(spelled.starts_with(extract::kInPlace) ? spelled : std::string_view{});
    }
    const auto path = store_.name(name);
    if (path == "[]") {
        return {}; // Java's `Store[]`: no class has its members
    }
    const bool rooted = rules_.nested_types != "::" || path.starts_with("::");
    return (rooted ? "" : "::") + std::string(path);
}

std::string_view FileTypes::self_of(TermId type) const {
    const auto& t = store_.term(present(type));
    return !exhausted() && t.kind == TermKind::nominal && solver_.is_self(t.name)
               ? store_.display_name(solver_.real(t.name))
               : std::string_view{};
}

bool FileTypes::readable(const Site& site) const {
    const auto& t = store_.term(foreign_base(site.type));
    const auto from = t.kind == TermKind::nominal ? store_.written_in(solver_.real(t.name)) : kNoId;
    return from == kNoId || from == store_.nesting(site.place);
}

TermId FileTypes::foreign_base(TermId type) const {
    type = present(type);
    while (store_.term(type).kind == TermKind::foreign) {
        type = store_.shallow_const(store_.args(type)[0]);
    }
    return type;
}

std::string FileTypes::foreign_path(TermId type, bool itself, std::string base_name) const {
    type = present(type); // a call through what may be nil is made on what else it is
    if (exhausted() || store_.term(type).kind != TermKind::foreign) {
        return {};
    }
    std::vector<std::string_view> steps;
    for (; store_.term(type).kind == TermKind::foreign;
         type = store_.shallow_const(store_.args(type)[0])) {
        auto step = store_.name(store_.term(type).name);
        if (rules_.properties_apart && step.starts_with(kPropertyMark)) {
            step.remove_prefix(kPropertyMark.size());
        }
        steps.push_back(step);
    }
    if (steps.front() == kClassItself && !itself) {
        return {}; // a class, not an instance: its name says it already
    }
    std::string out;
    if (const auto& base = store_.term(type); base.kind == TermKind::external) {
        out = std::string(store_.name(base.name)) + "()";
    } else if (base.kind == TermKind::nominal) {
        out = base_name.empty() ? hint(type) : std::move(base_name);
        if (out.empty()) {
            return {};
        }
    } else {
        return {};
    }
    for (auto s = steps.rbegin(); s != steps.rend(); ++s) {
        out += ' ';
        out += *s;
    }
    // A name the path syntax cannot hold (`ns . T`) is not a path.
    const auto words = static_cast<std::size_t>(std::ranges::count(out, ' '));
    return words == steps.size() ? out : std::string{};
}

std::string_view FileTypes::external_callee(TermId type) const {
    if (exhausted()) {
        return {};
    }
    const auto& t = store_.term(present(type));
    return t.kind == TermKind::external ? store_.name(t.name) : std::string_view{};
}

} // namespace ulsp::analysis::types
