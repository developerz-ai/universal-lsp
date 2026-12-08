// Types spelled for people: TypeScript's syntax for TypeScript, LuaLS's for
// Lua. Unknown is spelled `unknown` in both; past a nesting depth, `…`.
#include "analysis/types/infer.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
namespace {

constexpr int kMaxRenderDepth = 8;

class Renderer {
public:
    Renderer(const TypeStore& store, const Solver& solver, Style style)
        : store_(store), solver_(solver), style_(style) {}

    std::string operator()(TermId t, int depth) const {
        if (depth > kMaxRenderDepth) {
            return "…";
        }
        t = store_.shallow_const(t);
        const Term& term = store_.term(t);
        const bool ts = style_ == Style::typescript;
        switch (term.kind) {
        case TermKind::unknown:
        case TermKind::var:
        case TermKind::external:
            return "unknown";
        case TermKind::prim:
            return std::string(store_.name(term.name));
        case TermKind::statics:
            return (ts ? "typeof " : "") + std::string(store_.name(term.name));
        case TermKind::nominal:
            return nominal(t, depth);
        case TermKind::function: {
            const auto args = store_.args(t);
            std::string out = ts ? "(" : "fun(";
            for (std::size_t i = 0; i + 1 < args.size(); ++i) {
                out += (i == 0 ? "" : ", ") + (*this)(args[i], depth + 1);
            }
            return out + (ts ? ") => " : "): ") + (*this)(args.back(), depth + 1);
        }
        case TermKind::record: {
            const auto labels = store_.labels(t);
            const auto args = store_.args(t);
            std::string out = "{ ";
            for (std::size_t i = 0; i < labels.size(); ++i) {
                out += std::string(i == 0 ? ""
                                   : ts   ? "; "
                                          : ", ") +
                       std::string(store_.name(labels[i])) + ": " + (*this)(args[i], depth + 1);
            }
            return labels.empty() ? "{}" : out + " }";
        }
        case TermKind::table: {
            if (std::ranges::find(open_tables_, term.name) != open_tables_.end()) {
                return "…"; // a table that holds itself (`T.__index = T`)
            }
            open_tables_.push_back(term.name);
            std::vector<std::pair<std::string, TermId>> fields;
            for (const auto& [name, type] : solver_.table_fields(term.name)) {
                fields.emplace_back(store_.name(name), type);
            }
            std::ranges::sort(fields);
            std::string out = "{ ";
            for (std::size_t i = 0; i < fields.size(); ++i) {
                out += (i == 0 ? "" : ", ") + fields[i].first + ": " +
                       (*this)(fields[i].second, depth + 1);
            }
            open_tables_.pop_back();
            return fields.empty() ? "{}" : out + " }";
        }
        case TermKind::union_: {
            std::vector<std::string> parts;
            for (const auto m : store_.args(t)) {
                parts.push_back((*this)(m, depth + 1));
            }
            std::ranges::sort(parts);
            std::string out;
            for (const auto& p : parts) {
                out += (out.empty() ? "" : " | ") + p;
            }
            return out;
        }
        }
        return "unknown";
    }

private:
    std::string nominal(TermId t, int depth) const {
        const Term& term = store_.term(t);
        const auto args = store_.args(t);
        std::string name(store_.name(term.name));
        if (args.empty()) {
            return name;
        }
        if (style_ == Style::typescript && args.size() == 1 && store_.name(term.name) == "Array") {
            auto element = (*this)(args[0], depth + 1);
            const auto kind = store_.term(store_.shallow_const(args[0])).kind;
            if (kind == TermKind::union_ || kind == TermKind::function) {
                element = "(" + element + ")";
            }
            return element + "[]";
        }
        std::string out = name + "<";
        for (std::size_t i = 0; i < args.size(); ++i) {
            out += (i == 0 ? "" : ", ") + (*this)(args[i], depth + 1);
        }
        return out + ">";
    }

    const TypeStore& store_;
    const Solver& solver_;
    Style style_;
    /// Tables being rendered, outermost first.
    mutable std::vector<std::uint32_t> open_tables_;
};

} // namespace

bool FileTypes::known(TermId type) const {
    if (exhausted()) {
        return false;
    }
    const auto kind = store_.term(store_.shallow_const(type)).kind;
    return kind != TermKind::unknown && kind != TermKind::var && kind != TermKind::external;
}

std::string FileTypes::render(TermId type) const {
    if (exhausted()) {
        return "unknown";
    }
    return Renderer(store_, solver_, rules_.style)(type, 0);
}

std::string_view FileTypes::nominal_name(TermId type) const {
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
    return t.kind == TermKind::nominal ? store_.name(t.name) : std::string_view{};
}

std::string_view FileTypes::external_callee(TermId type) const {
    if (exhausted()) {
        return {};
    }
    const auto& t = store_.term(store_.shallow_const(type));
    return t.kind == TermKind::external ? store_.name(t.name) : std::string_view{};
}

} // namespace ulsp::analysis::types
