#include "bindings.hpp"

#include "lexical_hints.hpp"

#include <string>

namespace ulsp::analysis::extract::detail {
namespace {

bool is_self(std::string_view receiver) {
    return receiver == "self" || receiver == "this" || receiver == "$this" || receiver == "@";
}

// `outer` is `inner` or one of its ancestors (kNone: the file, which
// encloses everything).
bool encloses(const FileFacts& f, std::uint32_t outer, std::uint32_t inner) {
    for (auto s = inner;; s = f.defs.parent[s]) {
        if (s == outer) {
            return true;
        }
        if (s == kNone) {
            return false;
        }
    }
}

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

} // namespace

void bindings_into(FileFacts& f, std::string_view source, const ReceiverRules& rules,
                   Interner& intern) {
    const ConstructionSyntax construction{.type_call = rules.type_call,
                                          .literal = rules.literal,
                                          .any_case_literal = rules.any_case_literal,
                                          .new_method = rules.new_method};
    auto add = [&](std::string_view name, std::string_view type, std::uint32_t scope) {
        // Inside a field or variable definition the binding IS that member:
        // it is visible where the member is, one level up.
        if (scope != kNone &&
            (f.defs.kind[scope] == DefKind::field || f.defs.kind[scope] == DefKind::variable ||
             f.defs.kind[scope] == DefKind::constant)) {
            scope = f.defs.parent[scope];
        }
        if (!name.empty() && name != "_" && !type.empty() && name != type) {
            // Either view may point into f.strings, which interning the
            // other can reallocate: intern from copies.
            const std::string n(name);
            const std::string t(type);
            f.bindings.name.push_back(intern(n));
            f.bindings.type.push_back(intern(t));
            f.bindings.scope.push_back(scope);
        }
    };
    for (std::size_t i = 0; i < f.refs.size(); ++i) {
        const auto& range = f.refs.range[i].bytes;
        const auto receiver = f.str(f.refs.receiver[i]);
        auto scope = f.refs.enclosing[i];
        switch (f.refs.context[i]) {
        case RefContext::write: {
            if (!receiver.empty() && !is_self(receiver)) {
                break;
            }
            const auto at = scope; // where the assignment is, before promotion
            if (is_self(receiver)) {
                while (scope != kNone && !class_like(f.defs.kind[scope])) {
                    scope = f.defs.parent[scope];
                }
            }
            const auto name = f.str(f.refs.name[i]);
            auto type = constructed_type_after(source, range.end, construction);
            if (type.empty()) {
                // `self.repo = repo`: the type of a parameter bound just before,
                // inside the function the assignment is in (a sibling method's
                // `repo`, or a file-level one, is another variable).
                auto fn = at;
                while (fn != kNone && f.defs.kind[fn] != DefKind::function &&
                       f.defs.kind[fn] != DefKind::method) {
                    fn = f.defs.parent[fn];
                }
                const auto from = assigned_ident_after(source, range.end);
                for (std::size_t b = f.bindings.size(); b-- > 0 && !from.empty();) {
                    const auto bs = f.bindings.scope[b];
                    if (f.str(f.bindings.name[b]) == from && encloses(f, bs, at) &&
                        (fn == kNone || (bs != kNone && encloses(f, fn, bs)))) {
                        type = f.str(f.bindings.type[b]);
                        break;
                    }
                }
            }
            add(name, type, scope);
            break;
        }
        case RefContext::call:
        case RefContext::instantiate: {
            // `x = new Foo(`, `x = Foo::new(`: the construction starts at the
            // receiver when there is one.
            auto start = range.begin;
            if (!receiver.empty() && receiver != "?") {
                const auto at = source.rfind(receiver, range.begin);
                start = at == std::string_view::npos ? start : static_cast<std::uint32_t>(at);
            }
            // The callee's name is not the type: the initializer has to be
            // constructor-shaped, read by the same seam as a write's.
            const auto lhs = assigned_name_before(source, start);
            if (!lhs.empty()) {
                const auto end = static_cast<std::uint32_t>(lhs.data() - source.data()) +
                                 static_cast<std::uint32_t>(lhs.size());
                add(lhs, constructed_type_after(source, end, construction), scope);
            }
            break;
        }
        case RefContext::type: {
            std::string type(f.str(f.refs.name[i])); // outlives add()s that grow f.strings
            // `x: Foo`, or a qualified `x: a.b.Foo`: the annotation starts
            // where the qualifier does.
            auto start = range.begin;
            if (const auto q = static_cast<std::uint32_t>(receiver.size()) + 1;
                !receiver.empty() && receiver != "?" && start >= q &&
                source.substr(start - q, q) == std::string(receiver) + ".") {
                start -= q;
                if (f.language == "kotlin" || f.language == "java") {
                    type.assign(source.substr(start, range.end - start));
                }
            }
            if (receiver.empty() || start != range.begin) {
                add(annotated_name_before(source, start), type, scope);
            }
            if (rules.declarations == DeclarationOrder::type_name) {
                add(declared_name_after(source, range.end), type, scope);
            } else if (rules.declarations == DeclarationOrder::name_type) {
                add(go_declared_name_before(source, range.begin), type, scope);
            }
            break;
        }
        case RefContext::read:
        case RefContext::import:
        case RefContext::inherit:
        case RefContext::decorate:
            break;
        }
    }
}

} // namespace ulsp::analysis::extract::detail
