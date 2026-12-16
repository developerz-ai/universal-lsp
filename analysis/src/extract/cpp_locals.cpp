#include "cpp_locals.hpp"

#include <optional>

namespace ulsp::analysis::extract::detail {
namespace {

void drop_rows(Refs& refs, const std::vector<std::uint8_t>& drop) {
    const auto keep = [&](auto& column) {
        std::size_t out = 0;
        for (std::size_t r = 0; r < column.size(); ++r) {
            if (drop[r] == 0) {
                column[out++] = column[r];
            }
        }
        column.resize(out);
    };
    keep(refs.context);
    keep(refs.name);
    keep(refs.range);
    keep(refs.enclosing);
    keep(refs.receiver);
    keep(refs.receiver_is_path);
    keep(refs.receiver_type);
    keep(refs.receiver_via);
}

} // namespace

template <class Fn>
void CppLocals::around(std::string_view text, std::uint32_t at, Fn&& fn) const {
    by_name_.around(text, at, [&](std::uint32_t n) { return names_[n].at <= at && fn(n); });
}

bool CppLocals::doubtful(const Name& name, std::uint32_t at, const CppFacts& cpp) const {
    bool out = false;
    branches_.around({}, name.at, [&](std::uint32_t b) {
        out = at < cpp.conditionals[b].begin || at >= cpp.conditionals[b].end;
        return true; // when the innermost holds `at`, so do those around it
    });
    return out;
}

/// A read of a local variable has nothing in the workspace to find. One whose
/// local is in another branch of an `#if`, or under a nearer using statement,
/// may have: it stays, with every local it can mean.
void CppLocals::bind_references(FileFacts& facts, std::string_view source) {
    const auto& refs = facts.refs;
    const auto& cpp = *facts.cpp;
    std::vector<std::uint8_t> drop(refs.size());
    // `X` in `using X = int;` or `class X` in a template's parameters is what
    // the queries call a type reference: it is the declaration.
    std::vector<std::uint32_t> declared;
    declared.reserve(names_.size());
    for (const auto& name : names_) {
        declared.push_back(static_cast<std::uint32_t>(name.text.data() - source.data()));
    }
    std::ranges::sort(declared);
    std::vector<std::uint32_t> meant;
    for (std::uint32_t r = 0; r < refs.size(); ++r) {
        if (std::ranges::binary_search(declared, refs.range[r].bytes.begin)) {
            drop[r] = 1;
            continue;
        }
        if (refs.receiver[r].length != 0 || refs.context[r] == RefContext::write) {
            continue;
        }
        const auto at = refs.range[r].bytes.begin;
        meant.clear();
        bool bound = false;
        around(facts.str(refs.name[r]), at, [&](std::uint32_t n) {
            meant.push_back(n);
            bound = !doubtful(names_[n], at, cpp);
            return bound;
        });
        // A using statement further in may introduce the name instead.
        bool nearer = false;
        if (bound) {
            usings_.around({}, at, [&](std::uint32_t u) {
                nearer = cpp.usings.scope[u].begin > names_[meant.back()].scope.begin;
                return true;
            });
        }
        if (refs.context[r] == RefContext::read && bound && !nearer) {
            drop[r] = 1;
            continue;
        }
        for (const auto n : meant) {
            names_[n].used = true;
        }
    }
    drop_rows(facts.refs, drop);
}

void CppLocals::bind_arguments(FileFacts& facts, Interner& intern) const {
    const auto& refs = facts.refs;
    auto& cpp = facts.cpp.edit();
    std::uint32_t r = 0;
    for (std::size_t a = 0; a < arguments_.size();) {
        const auto call = arguments_[a].call;
        while (r < refs.size() && refs.range[r].bytes.begin < call) {
            ++r;
        }
        const bool known_call = r < refs.size() && refs.range[r].bytes.begin == call;
        const auto add = [&](std::string_view type) {
            cpp.argument_call.push_back(r);
            cpp.argument_type.push_back(intern(type));
        };
        bool known = false;
        bool unknown = false;
        for (; a < arguments_.size() && arguments_[a].call == call; ++a) {
            auto type = arguments_[a].type;
            if (!arguments_[a].variable.empty()) {
                around(arguments_[a].variable, arguments_[a].at, [&](std::uint32_t n) {
                    type = doubtful(names_[n], arguments_[a].at, cpp) ? "?" : names_[n].type;
                    return true;
                });
            }
            unknown = unknown || type == "?";
            if (known_call && !type.empty() && type != "?") {
                known = true;
                add(type);
            }
        }
        if (unknown && known) {
            add("?");
        }
    }
}

void CppLocals::index(const CppFacts& cpp) {
    for (std::uint32_t n = 0; n < names_.size(); ++n) {
        if (names_[n].kind == CppScope::block) {
            by_name_.add(names_[n].text, names_[n].scope, n);
        }
    }
    for (std::uint32_t u = 0; u < cpp.usings.size(); ++u) {
        if (cpp.usings.scope_kind[u] == CppScope::block) {
            usings_.add({}, cpp.usings.scope[u], u);
        }
    }
    for (std::uint32_t b = 0; b < cpp.conditionals.size(); ++b) {
        branches_.add({}, cpp.conditionals[b], b);
    }
    by_name_.index();
    usings_.index();
    branches_.index();
    std::ranges::stable_sort(arguments_, {}, &Argument::call);
}

std::string CppLocals::expanded(std::string_view expression, std::uint32_t at, const CppFacts& cpp,
                                int depth) const {
    constexpr int max_depth = 8;
    constexpr std::size_t max_text = 400;
    const auto base = expression.substr(0, expression.find(' '));
    if (depth > max_depth || expression.size() > max_text) {
        return {};
    }
    if (base == "this" || base.ends_with("{}")) {
        return std::string(expression);
    }
    const bool call = base.ends_with("()");
    std::optional<std::string> out;
    around(call ? base.substr(0, base.size() - 2) : base, at, [&](std::uint32_t n) {
        const auto& name = names_[n];
        out = doubtful(name, at, cpp) ? "?"
              : call                  ? std::string{} // of a local function object
                                      : expanded(name.value, name.at, cpp, depth + 1);
        return true;
    });
    if (!out) {
        return std::string(expression);
    }
    return out->empty() || *out == "?" ? *out : *out + std::string(expression.substr(base.size()));
}

void CppLocals::finish(FileFacts& facts, Interner& intern, std::string_view source) {
    index(*facts.cpp);
    bind_references(facts, source);
    bind_arguments(facts, intern);
    auto& hidden = facts.cpp.edit().hidden;
    for (const auto& name : names_) {
        if (name.kind == CppScope::block && !name.used) {
            continue;
        }
        hidden.name.push_back(intern(name.text));
        hidden.at.push_back(name.at);
        hidden.scope.push_back(name.scope);
        hidden.scope_kind.push_back(name.kind);
        std::string_view value = name.value;
        if (name.kind == CppScope::type && value.ends_with("{}")) {
            value.remove_suffix(2);
        } else if (!value.starts_with('=')) {
            value = {};
        }
        const bool told =
            !value.empty() && value != "=" && value.find(' ') == std::string_view::npos;
        hidden.type.push_back(told ? intern(value) : StrRef{});
    }
}

} // namespace ulsp::analysis::extract::detail
