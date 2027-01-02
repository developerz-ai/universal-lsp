#include "analysis/types/infer.hpp"

#include "called_types.hpp"
#include "engine/core/error.hpp"
#include "generator.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::types {
namespace {

Builtins builtins_for(TypeStore& store, const TypeRules& rules) {
    Builtins b;
    b.python_mro = rules.style == Style::python;
    b.own_self = b.python_mro || rules.style == Style::typescript;
    b.copies = b.own_self || rules.style == Style::lua;
    b.safe_calls_nullable = rules.style == Style::csharp || rules.style == Style::kotlin;
    b.overloads = rules.style == Style::kotlin;
    if (!rules.array_type.empty()) {
        b.array = store.intern(rules.array_type);
    }
    if (!rules.promise_type.empty()) {
        b.promise = store.intern(rules.promise_type);
        b.javascript_await = rules.promise_type == "Promise";
        if (b.javascript_await) {
            b.then = store.intern("then");
        }
    }
    if (rules.style == Style::go) {
        b.channel = store.intern(kGoChannel);
        b.map = store.intern(kGoMap);
    }
    b.open_classes = rules.open_classes;
    b.open_bases = rules.style == Style::typescript;
    b.closed_classes = rules.closed_classes;
    b.wrappers = !rules.wrappers.empty();
    b.names_values = rules.style == Style::typescript;
    if (b.names_values && b.closed_classes) {
        store.passed().keep();
    }
    if (!rules.constructor.empty()) {
        b.constructor = store.intern(rules.constructor);
    }
    for (const auto& n : rules.nullish) {
        b.nullish.push_back(store.prim(n));
    }
    return b;
}

std::string place(const Provenance& p) {
    return std::to_string(p.line + 1) + ":" + std::to_string(p.column + 1);
}

std::string span_text(const extract::Span& s, std::string_view source) {
    const auto line_col = [source](std::uint32_t at) {
        std::uint32_t line = 1;
        std::uint32_t col = 1;
        for (std::uint32_t i = 0; i < at && i < source.size(); ++i) {
            if (source[i] == '\n') {
                ++line;
                col = 1;
            } else {
                ++col;
            }
        }
        return std::to_string(line) + ":" + std::to_string(col);
    };
    return line_col(s.begin) + "-" + line_col(s.end);
}

std::string_view kind_name(SiteKind k) {
    switch (k) {
    case SiteKind::name:
        return "name";
    case SiteKind::member:
        return "member";
    case SiteKind::receiver:
        return "receiver";
    case SiteKind::undecided:
        return "undecided";
    case SiteKind::def_type:
        return "def";
    case SiteKind::declared:
        return "declared";
    }
    return "?";
}

} // namespace

FileTypes::FileTypes(const TypeRules& rules, std::uint64_t budget)
    : rules_(rules), solver_(store_, budget, builtins_for(store_, rules)) {}

std::unique_ptr<FileTypes> infer(const RuleIndex& index, TSNode root, std::string_view source,
                                 const InferOptions& options) {
    if (ts_node_is_null(root) || ts_node_language(root) != index.language()) {
        throw core::InvariantError("types::infer",
                                   "a null root, or a tree of another grammar than the rules'",
                                   "infer a parsed tree's root with its language's rule index");
    }
    const auto& rules = index.rules();
    auto out = std::make_unique<FileTypes>(rules, options.budget);
    detail::Checks checks;
    auto& doubts = out->solver_.doubts();
    doubts.dynamic = rules.style == Style::python || rules.style == Style::typescript ||
                     rules.style == Style::lua;
    doubts.declared_functions = doubts.dynamic && rules.closed_classes;
    doubts.open_members = (doubts.dynamic && !rules.closed_classes) || rules.style == Style::ruby;
    detail::Generator generator(index, source, out->solver_, out->sites_, checks, options);
    out->cancelled_ = !generator.run(root);
    if (!out->exhausted()) {
        out->solver_.find_doubts(rules.style);
    }
    if (!out->exhausted() && !ts_node_has_error(root)) {
        detail::check(checks, out->solver_, rules, out->diagnostics_);
        if (out->exhausted()) {
            out->diagnostics_.clear(); // the check itself ran out: nothing is trusted
        }
    }
    detail::CalledTypes called(out->store_, out->solver_, rules.array_type, source);
    const auto solved = [&](TermId origin) {
        return out->exhausted() ? out->store_.unknown()
                                : called.of(origin, out->solver_.zonk(origin));
    };
    for (auto& s : out->sites_) {
        s.type = solved(s.origin);
    }
    out->implemented_ = std::move(generator.implemented());
    for (auto& each : out->implemented_) {
        each.type = solved(each.type);
    }
    auto key = [](const Site& s) {
        return std::tuple{s.span.begin, ~s.span.end, s.kind, s.type, s.origin};
    };
    std::ranges::sort(out->sites_, {}, key);
    const auto dup = std::ranges::unique(out->sites_, [](const Site& a, const Site& b) {
        return a.span == b.span && a.kind == b.kind && a.type == b.type;
    });
    out->sites_.erase(dup.begin(), dup.end());
    return out;
}

std::vector<Reason> FileTypes::explain(TermId origin) const {
    std::vector<Reason> out;
    for (const auto i : solver_.explain(origin)) {
        const auto& why = solver_.log()[i].why;
        if (out.empty() || out.back().detail != why.rule ||
            out.back().where.span.begin != why.span.begin) { // a call, and what it is handed
            out.push_back({.where = why, .detail = std::string(why.rule)});
        }
    }
    return out;
}

std::optional<TypeAt> FileTypes::at(std::uint32_t offset, std::string_view source) const {
    if (exhausted()) {
        return std::nullopt;
    }
    const Site* best = nullptr;
    for (const auto& s : sites_) {
        if (s.span.begin > offset) {
            break;
        }
        if ((s.kind != SiteKind::name && s.kind != SiteKind::member) || offset > s.span.end ||
            !known(s.type)) {
            continue;
        }
        if (best == nullptr || s.span.end - s.span.begin <= best->span.end - best->span.begin) {
            best = &s;
        }
    }
    if (best == nullptr) {
        return std::nullopt;
    }
    return TypeAt{
        .span = best->span, .type = render_at(*best, source), .why = explain(best->origin)};
}

std::vector<TypeHint> FileTypes::hints(std::uint32_t begin, std::uint32_t end) const {
    std::vector<TypeHint> out;
    if (exhausted()) {
        return out;
    }
    for (const auto& s : sites_) {
        if (s.kind == SiteKind::declared && s.span.end >= begin && s.span.end <= end &&
            known(s.type)) {
            out.push_back({.offset = s.span.end, .label = ": " + render(s.type)});
        }
    }
    return out;
}

std::string FileTypes::dump(std::string_view source) const {
    std::string out = "types ";
    out += plugin::type_style_names[static_cast<std::size_t>(rules_.style)];
    out += exhausted() ? " exhausted\n" : "\n";
    for (const auto& s : sites_) {
        if (!known(s.type)) {
            continue;
        }
        const auto b = s.span.begin;
        const auto e = std::min<std::size_t>(s.span.end, source.size());
        out += span_text(s.span, source) + " " + std::string(kind_name(s.kind)) + " " +
               std::string(source.substr(b, e - b)) + ": " + render(s.type);
        const auto why = explain(s.origin);
        if (!why.empty()) {
            out += "  <-";
            for (const auto& r : why) {
                out += " " + r.detail + "@" + place(r.where);
            }
        }
        out += '\n';
    }
    for (const auto& e : solver_.errors()) {
        const auto& c = solver_.log()[e.constraint];
        out += std::string(e.kind == ErrorKind::infinite ? "error infinite " : "error mismatch ") +
               std::string(c.why.rule) + "@" + place(c.why) + '\n';
    }
    return out;
}

} // namespace ulsp::analysis::types
