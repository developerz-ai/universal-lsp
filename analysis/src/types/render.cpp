// Types spelled for people, the way each language's own tools spell them (LuaLS for Lua, RBS for
// Ruby). Unknown is spelled `unknown` in all; past a nesting depth, `…`.
#include "analysis/extract/csharp_type_identity.hpp"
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
          ruby_(rules.style == Style::ruby), csharp_(rules.style == Style::csharp),
          how_(spelling(rules.style)), array_(rules.array_type), nullish_(rules.nullish) {}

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

    std::string label(Sym name) const {
        const auto spelled = shown(name);
        if (!csharp_ || spelled.find('`') == std::string_view::npos) {
            return std::string(spelled);
        }
        return solver_.is_class(solver_.real(name))
                   ? extract::csharp_unqualified(extract::csharp_leaf(spelled))
                   : extract::csharp_unqualified(spelled);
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
            return std::string(how_.statics_open) + label(term.name) +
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
        auto name = label(term.name);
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
    bool csharp_;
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

} // namespace ulsp::analysis::types
