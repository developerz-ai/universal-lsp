#include "bindings.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "lexical_hints.hpp"

#include <optional>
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

// The type in this file that `member`'s qualified name puts it in, or kNone.
std::uint32_t owner_row(const FileFacts& f, std::uint32_t member) {
    const auto qualified = f.str(f.defs.qualified_name[member]);
    const auto name = f.str(f.defs.name[member]);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        const auto owner = f.str(f.defs.qualified_name[d]);
        if (class_like(f.defs.kind[d]) && qualified.size() > owner.size() + name.size() &&
            qualified.starts_with(owner) && qualified.ends_with(name) &&
            qualified.substr(owner.size(), qualified.size() - owner.size() - name.size())
                    .find_first_not_of(".:") == std::string_view::npos) {
            return d;
        }
    }
    return kNone;
}

// `Foo` in TypeScript's `Foo[]`, `Foo<T>[]` and `Foo["key"]`: what has the
// annotation is no Foo. From the tree: a comment may stand before the bracket.
bool element_of(TSNode type) {
    auto parent = parse::parent_of(type);
    const auto wraps = [](std::string_view kind) {
        return kind == "generic_type" || kind == "nested_type_identifier";
    };
    while (!ts_node_is_null(parent) && wraps(ts_node_type(parent))) {
        parent = parse::parent_of(parent);
    }
    const std::string_view around = ts_node_is_null(parent) ? "" : ts_node_type(parent);
    return around == "array_type" || around == "lookup_type";
}

// The type parameter names a `type_parameters` list declares: `T` in Java's
// `<T extends Shape>`, `K` and `T` in Go's `[K, T any]`. A list's entry names
// itself by its `name` fields (Go) or by its first type identifier (Java).
bool lists_type_parameter(TSNode list, std::string_view name, std::string_view source) {
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto entry = ts_node_named_child(list, i);
        if (!ts_node_is_null(ts_node_child_by_field_name(entry, "name", 4))) {
            for (std::uint32_t c = 0; c < ts_node_child_count(entry); ++c) {
                const char* field = ts_node_field_name_for_child(entry, c);
                if (field != nullptr && std::string_view(field) == "name" &&
                    parse::node_text(ts_node_child(entry, c), source) == name) {
                    return true;
                }
            }
            continue;
        }
        for (std::uint32_t c = 0; c < ts_node_named_child_count(entry); ++c) {
            const auto part = ts_node_named_child(entry, c);
            const std::string_view kind = ts_node_type(part);
            if (kind == "type_identifier" || kind == "identifier") {
                if (parse::node_text(part, source) == name) {
                    return true;
                }
                break;
            }
        }
    }
    return false;
}

// Go's `func (b *Box[T]) Use(x T)`: the receiver's type arguments name the
// method's type parameters.
bool receiver_type_parameter(TSNode method, std::string_view name, std::string_view source) {
    const auto receiver = ts_node_child_by_field_name(method, "receiver", 8);
    if (ts_node_is_null(receiver)) {
        return false;
    }
    std::vector<TSNode> todo{receiver};
    while (!todo.empty()) {
        const auto node = todo.back();
        todo.pop_back();
        const std::string_view kind = ts_node_type(node);
        if (kind == "type_identifier" && parse::node_text(node, source) == name) {
            const auto up = parse::parent_of(node);
            const auto upper = ts_node_is_null(up) ? up : parse::parent_of(up);
            const auto in_arguments = [](TSNode n) {
                return !ts_node_is_null(n) && std::string_view(ts_node_type(n)) == "type_arguments";
            };
            if (in_arguments(up) || in_arguments(upper)) {
                return true;
            }
        }
        for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
            todo.push_back(ts_node_named_child(node, i));
        }
    }
    return false;
}

// `T x` where an enclosing declaration lists `T` as a type parameter: `T` is
// no class of that name, and binding it would link `x.run()` to one.
// The walk is bounded so that a type deep in nested code costs no more than
// this: past it the name binds as it did before type parameters were known.
constexpr int kTypeParameterReach = 64;

bool names_type_parameter(TSNode type, std::string_view name, std::string_view source) {
    int reach = kTypeParameterReach;
    for (auto at = parse::parent_of(type); !ts_node_is_null(at) && reach-- > 0;
         at = parse::parent_of(at)) {
        const auto list = ts_node_child_by_field_name(at, "type_parameters", 15);
        if (!ts_node_is_null(list) && lists_type_parameter(list, name, source)) {
            return true;
        }
        if (std::string_view(ts_node_type(at)) == "method_declaration" &&
            receiver_type_parameter(at, name, source)) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<std::uint32_t> bindings_into(FileFacts& f, std::string_view source,
                                         const ReceiverRules& rules,
                                         std::span<const std::uint32_t> members,
                                         std::span<const TSNode> names, Interner& intern) {
    const ConstructionSyntax construction{.type_call = rules.type_call,
                                          .literal = rules.literal,
                                          .any_case_literal = rules.any_case_literal,
                                          .new_method = rules.new_method};
    const bool cpp = f.language == "cpp";
    std::vector<std::uint32_t> made_by;
    std::uint32_t row = 0; // the reference being read
    const auto bind = [&](std::string_view name, std::string_view type, std::uint32_t scope,
                          std::uint32_t at) {
        if (name.empty() || name == "_" || type.empty() || name == type) {
            return;
        }
        // Either view may point into f.strings, which interning the
        // other can reallocate: intern from copies.
        const std::string n(name);
        const std::string t(type);
        f.bindings.name.push_back(intern(n));
        f.bindings.type.push_back(intern(t));
        f.bindings.scope.push_back(scope);
        made_by.push_back(row);
        if (cpp) {
            f.bindings.at.push_back(at);
        }
    };
    // Where the last `Type name` declared its name: an initializer right after
    // it adds no second type (`Shape s = new Circle()`).
    const char* declared = nullptr;
    // PHP declares `$repo` and reaches it as `$this->repo`.
    const auto member_name = [](std::string_view name) {
        return name.starts_with('$') ? name.substr(1) : name;
    };
    // `at`: where the type is spelled, what C++ looks its name up from.
    auto add = [&](std::string_view name, std::string_view type, std::uint32_t scope,
                   std::uint32_t at) {
        // Inside a field or variable definition the binding IS that member:
        // it is visible where the member is, one level up.
        if (scope != kNone &&
            (f.defs.kind[scope] == DefKind::field || f.defs.kind[scope] == DefKind::variable ||
             f.defs.kind[scope] == DefKind::constant)) {
            const auto member = scope;
            scope = f.defs.parent[scope];
            if (f.defs.kind[member] == DefKind::field) {
                name = member_name(name);
                // A member qualified by its owner, not nested in it (a Swift
                // extension's property): visible in that type, never file-wide.
                if (scope == kNone) {
                    scope = owner_row(f, member);
                    if (scope == kNone) {
                        return;
                    }
                }
            }
        } else if (scope != kNone && !members.empty()) {
            const auto in = f.defs.range[scope].bytes;
            const auto member_row = std::ranges::find_if(members, [&](std::uint32_t m) {
                const auto there = f.defs.name_range[m].bytes;
                return in.begin <= there.begin && there.end <= in.end &&
                       f.str(f.defs.name[m]) == member_name(name);
            });
            if (member_row != members.end()) {
                const std::string member(member_name(name));
                const std::string typed(type);
                bind(member, typed, f.defs.parent[*member_row], at);
                if (member == name) {
                    return; // Ruby's `@repo`; PHP's `$repo` is the parameter too
                }
                bind(name, typed, scope, at);
                return;
            }
        }
        bind(name, type, scope, at);
    };
    for (std::uint32_t i = 0; i < f.refs.size(); ++i) {
        row = i;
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
            add(name, type, scope, range.begin);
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
            if (!lhs.empty() && lhs.data() != declared) {
                const auto end = static_cast<std::uint32_t>(lhs.data() - source.data()) +
                                 static_cast<std::uint32_t>(lhs.size());
                add(lhs, constructed_type_after(source, end, construction), scope, range.begin);
            }
            break;
        }
        case RefContext::type: {
            std::string type(f.str(f.refs.name[i])); // outlives add()s that grow f.strings
            // Asked only where a binding would be added: most type references bind nothing.
            const bool bare = receiver.empty();
            auto bind_type = [&, parameter = std::optional<bool>{}](std::string_view name) mutable {
                if (name.empty()) {
                    return;
                }
                if (!parameter) {
                    parameter = bare && names_type_parameter(names[i], type, source);
                }
                if (!*parameter) {
                    add(name, type, scope, range.begin);
                }
            };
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
            if (cpp && f.refs.receiver_is_path[i] != 0 && receiver != "?") {
                type.insert(0, std::string(receiver) + "::"); // `other::Store s` is no `Store`
            }
            if (const auto name = annotated_name_before(source, start);
                !name.empty() && (receiver.empty() || start != range.begin) &&
                !element_of(names[i]) && !union_type(source, range.end)) {
                bind_type(name);
            }
            if (rules.declarations == DeclarationOrder::type_name) {
                const auto name = declared_name_after(source, range.end);
                declared = name.empty() ? declared : name.data();
                bind_type(name);
            } else if (rules.declarations == DeclarationOrder::name_type) {
                bind_type(go_declared_name_before(source, range.begin));
            }
            break;
        }
        case RefContext::read:
        case RefContext::import:
        case RefContext::inherit:
        case RefContext::decorate:
        case RefContext::constant: // `type: GET` is a hash pair, not an annotation
            break;
        }
    }
    return made_by;
}

} // namespace ulsp::analysis::extract::detail
