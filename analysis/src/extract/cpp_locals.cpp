#include "cpp_locals.hpp"

#include "cpp_local_scope.hpp"
#include "refs_rows.hpp"
#include "text_scan.hpp"

namespace ulsp::analysis::extract::detail {

template <class Fn>
void CppLocals::around(std::string_view text, std::uint32_t at, Fn&& fn) const {
    by_name_.around(text, at, [&](std::uint32_t n) {
        return names_[n].at <= at && !names_[n].function && fn(n);
    });
}

bool CppLocals::doubtful(const Name& name, std::uint32_t at, const CppFacts& cpp) const {
    bool out = false;
    branches_.around({}, name.at, [&](std::uint32_t b) {
        out = at < cpp.conditionals[b].begin || at >= cpp.conditionals[b].end;
        return true; // when the innermost holds `at`, so do those around it
    });
    return out;
}

/// A read or write of a local variable has nothing in the workspace to find. One
/// whose local is in another branch of an `#if`, or under a nearer using
/// statement, may have: it stays, with every local it can mean.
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
        if (refs.receiver_is_path[r] != 0) {
            // `T` of `T::f`: what is inside another `T` is not meant.
            use_heads(std::string(facts.str(refs.receiver[r])) + "::", refs.range[r].bytes.begin);
        }
        if (refs.receiver[r].length != 0 || refs.context[r] == RefContext::macro) {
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
        const bool value =
            refs.context[r] == RefContext::read || refs.context[r] == RefContext::write;
        if (value && bound && !nearer) { // as may `{ enum { A }; use(A); }`, or a function there
            values_.around(facts.str(refs.name[r]), at, [&](std::uint32_t d) {
                nearer = cpp_local_scope(facts, d).begin > names_[meant.back()].scope.begin;
                return true;
            });
        }
        if (value && bound && !nearer) {
            drop[r] = 1;
            continue;
        }
        for (const auto n : meant) {
            names_[n].used = true;
        }
    }
    keep_refs(facts.refs, [&](std::size_t r) { return drop[r] == 0; });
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
        bool unknown = false;
        for (; a < arguments_.size() && arguments_[a].call == call; ++a) {
            auto type = arguments_[a].type;
            if (!arguments_[a].variable.empty()) {
                around(arguments_[a].variable, arguments_[a].at, [&](std::uint32_t n) {
                    type = doubtful(names_[n], arguments_[a].at, cpp) ? "?" : names_[n].type;
                    return true;
                });
                around(type, arguments_[a].at, [&](std::uint32_t n) {
                    type = names_[n].value == "=" ? "?" : type; // `T t` in a template of `T`
                    return true;
                });
            }
            unknown = unknown || type == "?";
            if (known_call && !type.empty() && type != "?") {
                add(type);
            }
        }
        if (unknown && known_call) {
            add("?");
        }
    }
}

void CppLocals::index(const FileFacts& facts) {
    const auto& cpp = *facts.cpp;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.kind[d] == DefKind::enum_member || facts.defs.kind[d] == DefKind::function) {
            if (const auto scope = cpp_local_scope(facts, d); !scope.empty()) {
                values_.add(facts.str(facts.defs.name[d]), scope, d);
            }
        }
    }
    values_.index();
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

CppLocals::Value CppLocals::value(std::string_view expression, std::uint32_t at,
                                  const CppFacts& cpp, int depth) const {
    constexpr int max_depth = 8;
    constexpr std::size_t max_text = 400;
    const auto base = expression.substr(0, expression.find(' '));
    if (depth > max_depth || expression.size() > max_text) {
        return {{}, at};
    }
    Value out{std::string(expression), at};
    if (base == "this" || base.ends_with("{}")) {
        return out;
    }
    const bool call = base.ends_with("()");
    const auto called = call ? base.substr(0, base.size() - 2) : base;
    by_name_.around(called, at, [&](std::uint32_t n) {
        const auto& name = names_[n];
        if (name.at > at) {
            return false;
        }
        if (name.function && call) {
            return true; // the function itself
        }
        if (doubtful(name, at, cpp)) {
            out.text = "?";
            return true;
        }
        // Not told of a local function object.
        auto inner = call ? Value{{}, at} : value(name.value, name.value_at, cpp, depth + 1);
        if (!inner.text.empty() && inner.text != "?") {
            inner.text += expression.substr(base.size());
        }
        out = std::move(inner);
        return true;
    });
    return out;
}

bool CppLocals::rebound(std::string_view base, std::uint32_t from, std::uint32_t to,
                        const FileFacts& facts) const {
    const auto between = [&](const auto& rows, auto&& begin) {
        const auto next = std::ranges::upper_bound(rows, from, {}, begin);
        return next != rows.end() && begin(*next) < to;
    };
    if (between(facts.defs.range, [](const Range& r) { return r.bytes.begin; }) ||
        between(facts.cpp->usings.statement, [](Span s) { return s.begin; }) ||
        between(facts.namespace_aliases->statement, [](Span s) { return s.begin; }) ||
        between(facts.namespace_directives->statement, [](Span s) { return s.begin; })) {
        return true;
    }
    bool out = false; // a variable, an alias or a template parameter in the block
    for (std::size_t i = 0; i < base.size() && !out;) {
        const auto word = base.substr(i, skip_fwd(base, static_cast<std::uint32_t>(i), ident) - i);
        by_name_.around(word, to, [&](std::uint32_t n) { return out = names_[n].at > from; });
        i += std::max<std::size_t>(word.size(), 1);
    }
    return out;
}

std::string CppLocals::expanded(std::string_view expression, std::uint32_t at,
                                const FileFacts& facts) const {
    auto out = value(expression, at, *facts.cpp, 0);
    if (out.at < at && !out.text.empty() && out.text != "?" &&
        rebound(std::string_view(out.text).substr(0, out.text.find(' ')), out.at, at, facts)) {
        out.text.insert(0, "@" + std::to_string(at - out.at) + " ");
    }
    return std::move(out.text);
}

void CppLocals::use_heads(std::string_view text, std::uint32_t at) {
    for (std::size_t i = 0; i < text.size();) {
        const auto word = text.substr(i, skip_fwd(text, static_cast<std::uint32_t>(i), ident) - i);
        const bool head = i == 0 || text[i - 1] != ':';
        i += std::max<std::size_t>(word.size(), 1);
        if (head && !word.empty() && text.substr(i).starts_with("::")) {
            around(word, at, [&](std::uint32_t n) {
                names_[n].used = true;
                return false;
            });
        }
    }
}

void CppLocals::finish(FileFacts& facts, Interner& intern, std::string_view source) {
    index(facts);
    for (const auto& [text, at] : read_) {
        use_heads(text, at);
    }
    for (const auto& name : names_) {
        use_heads(name.value, name.value_at);
    }
    bind_references(facts, source);
    bind_arguments(facts, intern);
    // A name with a definition row is found by that; an alias's says what it is.
    std::vector<std::uint32_t> defined;
    defined.reserve(facts.defs.size());
    for (const auto& name : facts.defs.name_range) {
        defined.push_back(name.bytes.begin);
    }
    std::ranges::sort(defined);
    auto& hidden = facts.cpp.edit().hidden;
    for (const auto& name : names_) {
        const auto at = static_cast<std::uint32_t>(name.text.data() - source.data());
        if ((name.kind == CppScope::block && !name.used) ||
            (!name.value.starts_with('=') && std::ranges::binary_search(defined, at))) {
            continue;
        }
        hidden.name.push_back(intern(name.text));
        hidden.at.push_back(name.at);
        hidden.scope.push_back(name.scope);
        hidden.scope_kind.push_back(name.kind);
        const std::string_view value =
            name.value.starts_with('=') && name.value.find(' ') == std::string::npos
                ? std::string_view(name.value)
                : std::string_view{};
        hidden.type.push_back(value.empty() ? StrRef{} : intern(value));
    }
}

} // namespace ulsp::analysis::extract::detail
