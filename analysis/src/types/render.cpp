// Types spelled for people: TypeScript's syntax for TypeScript, LuaLS's for
// Lua, Python's annotations for Python, RBS for Ruby. Unknown is spelled `unknown` in all;
// past a nesting depth, `…`.
#include "analysis/types/infer.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
namespace {

constexpr int kMaxRenderDepth = 8;
constexpr std::size_t kMaxRenderBytes = 4096;
constexpr std::size_t kNodeCost = 16;

class Renderer {
public:
    Renderer(const TypeStore& store, const Solver& solver, const TypeRules& rules)
        : store_(store), solver_(solver), style_(rules.style), nullish_(rules.nullish) {}

    std::string render(TermId type) {
        auto out = spell(type, 0);
        return exhausted_ ? "…" : std::move(out);
    }

private:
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
            if (!consume(store_.display_name(term.name).size())) {
                return {};
            }
        }
        const bool ts = style_ == Style::typescript;
        const bool py = style_ == Style::python;
        switch (term.kind) {
        case TermKind::unknown:
        case TermKind::var:
        case TermKind::external:
        case TermKind::foreign:
            return "unknown";
        case TermKind::prim:
            return std::string(store_.name(term.name));
        case TermKind::statics:
            if (py) {
                return "type[" + std::string(store_.name(term.name)) + "]";
            }
            if (style_ == Style::ruby) {
                return "singleton(" + std::string(store_.display_name(term.name)) + ")";
            }
            return (ts ? "typeof " : "") + std::string(store_.display_name(term.name));
        case TermKind::nominal:
            return nominal(t, depth);
        case TermKind::function: {
            const auto args = store_.args(t);
            if (style_ == Style::ruby) {
                // RBS's "any arguments": a method's parameters have no type here.
                return "(?) -> " + spell(args.back(), depth + 1);
            }
            std::string out = ts || py ? "(" : "fun(";
            for (std::size_t i = 0; i + 1 < args.size() && !exhausted_; ++i) {
                out += (i == 0 ? "" : ", ") + spell(args[i], depth + 1);
            }
            return out + (ts ? ") => " : py ? ") -> " : "): ") + spell(args.back(), depth + 1);
        }
        case TermKind::record: {
            const auto labels = store_.labels(t);
            const auto args = store_.args(t);
            std::string out = "{ ";
            for (std::size_t i = 0; i < labels.size() && !exhausted_; ++i) {
                const auto label = store_.name(labels[i]);
                if (!consume(label.size())) {
                    return {};
                }
                out += std::string(i == 0 ? ""
                                   : ts   ? "; "
                                          : ", ") +
                       std::string(label) + ": " + spell(args[i], depth + 1);
            }
            return labels.empty() ? "{}" : out + " }";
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
            std::string out = "{ ";
            for (std::size_t i = 0; i < fields.size() && !exhausted_; ++i) {
                out += (i == 0 ? "" : ", ") + std::string(fields[i].first) + ": " +
                       spell(fields[i].second, depth + 1);
            }
            open_tables_.pop_back();
            return fields.empty() ? "{}" : out + " }";
        }
        case TermKind::union_: {
            // Sorted, the null-like last: `Store | None`, `number | undefined`.
            std::vector<std::pair<bool, std::string>> parts;
            for (const auto m : store_.args(t)) {
                auto part = spell(m, depth + 1);
                if (exhausted_) {
                    return {};
                }
                const bool null_like = std::ranges::find(nullish_, part) != nullish_.end();
                parts.emplace_back(null_like, std::move(part));
            }
            std::ranges::sort(parts);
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
        std::string name(store_.display_name(term.name));
        if (args.empty()) {
            return name;
        }
        if (style_ == Style::typescript && args.size() == 1 && store_.name(term.name) == "Array") {
            auto element = spell(args[0], depth + 1);
            const auto kind = store_.term(store_.shallow_const(args[0])).kind;
            if (kind == TermKind::union_ || kind == TermKind::function) {
                element = "(" + element + ")";
            }
            return element + "[]";
        }
        const bool py = style_ == Style::python;
        std::string out = name + (py ? "[" : "<");
        for (std::size_t i = 0; i < args.size() && !exhausted_; ++i) {
            out += (i == 0 ? "" : ", ") + spell(args[i], depth + 1);
        }
        return out + (py ? "]" : ">");
    }

    const TypeStore& store_;
    const Solver& solver_;
    Style style_;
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

std::string FileTypes::render(TermId type) const {
    if (exhausted()) {
        return "unknown";
    }
    return Renderer(store_, solver_, rules_).render(type);
}

std::string FileTypes::nominal_name(TermId type) const {
    if (exhausted()) {
        return {};
    }
    type = store_.shallow_const(type);
    if (store_.term(type).kind == TermKind::union_) {
        // `Store | undefined`: a member access goes to the one non-null-like member.
        TermId kept = kNoId;
        for (const auto m : store_.args(type)) {
            const auto s = store_.shallow_const(m);
            const auto& t = store_.term(s);
            if (t.kind == TermKind::prim &&
                std::ranges::find(rules_.nullish, store_.name(t.name)) != rules_.nullish.end()) {
                continue;
            }
            if (kept != kNoId) {
                return {};
            }
            kept = s;
        }
        if (kept == kNoId) {
            return {};
        }
        type = kept;
    }
    const auto& t = store_.term(type);
    return t.kind == TermKind::nominal ? path_name(t.name) : std::string{};
}

std::string FileTypes::path_name(Sym name) const {
    name = solver_.is_self(name) ? solver_.real(name) : name;
    if (store_.written_in(name) != kNoId) {
        return std::string(store_.display_name(name)); // `readable` says where it means this type
    }
    // Persisted receiver facts do not carry a local type's lexical identity.
    if (store_.is_scoped(name)) {
        return {};
    }
    const auto path = store_.name(name);
    const bool rooted = rules_.nested_types != "::" || path.starts_with("::");
    return (rooted ? "" : "::") + std::string(path);
}

bool FileTypes::is_self(TermId type) const {
    const auto& t = store_.term(store_.shallow_const(type));
    return !exhausted() && t.kind == TermKind::nominal && solver_.is_self(t.name);
}

bool FileTypes::readable(const Site& site) const {
    auto type = store_.shallow_const(site.type);
    while (store_.term(type).kind == TermKind::foreign) {
        type = store_.shallow_const(store_.args(type)[0]);
    }
    const auto& t = store_.term(type);
    const auto from = t.kind == TermKind::nominal ? store_.written_in(t.name) : kNoId;
    return from == kNoId || from == site.nesting;
}

std::string FileTypes::foreign_path(TermId type) const {
    type = store_.shallow_const(type);
    if (exhausted() || store_.term(type).kind != TermKind::foreign) {
        return {};
    }
    std::vector<std::string_view> steps;
    for (; store_.term(type).kind == TermKind::foreign;
         type = store_.shallow_const(store_.args(type)[0])) {
        steps.push_back(store_.name(store_.term(type).name));
    }
    if (steps.front() == kClassItself) {
        return {}; // a class, not an instance: its name says it already
    }
    std::string out;
    if (const auto& base = store_.term(type); base.kind == TermKind::external) {
        out = std::string(store_.name(base.name)) + "()";
    } else if (base.kind == TermKind::nominal) {
        out = path_name(base.name);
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
    const auto& t = store_.term(store_.shallow_const(type));
    return t.kind == TermKind::external ? store_.name(t.name) : std::string_view{};
}

} // namespace ulsp::analysis::types
