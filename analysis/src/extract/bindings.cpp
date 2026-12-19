#include "bindings.hpp"

#include "analysis/parse/parent_cache.hpp"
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

std::uint8_t binding_cv(TSNode node, std::string_view source) {
    for (auto parent = parse::parent_of(node); !ts_node_is_null(parent);
         parent = parse::parent_of(parent)) {
        const std::string_view kind = ts_node_type(parent);
        if (kind != "parameter_declaration" && kind != "declaration" &&
            kind != "field_declaration") {
            continue;
        }
        std::uint8_t cv = 0;
        for (std::uint32_t i = 0; i < ts_node_named_child_count(parent); ++i) {
            const auto child = ts_node_named_child(parent, i);
            const std::string_view child_kind = ts_node_type(child);
            if (child_kind == "type_qualifier") {
                const auto text = source.substr(
                    ts_node_start_byte(child), ts_node_end_byte(child) - ts_node_start_byte(child));
                if (text == "const")
                    cv |= 1;
                if (text == "volatile")
                    cv |= 2;
            }
        }
        return cv;
    }
    return 4;
}

std::string_view cpp_declarator_name(TSNode node, std::string_view source) {
    auto parent = parse::parent_of(node);
    while (!ts_node_is_null(parent)) {
        const std::string_view kind = ts_node_type(parent);
        if (kind == "call_expression" || kind == "new_expression" || kind == "init_declarator" ||
            kind == "template_argument_list" || kind == "template_parameter_list" ||
            kind == "function_definition") {
            return {};
        }
        if (kind == "parameter_declaration" || kind == "declaration" ||
            kind == "field_declaration") {
            auto declarator = ts_node_child_by_field_name(parent, "declarator", 10);
            while (!ts_node_is_null(declarator)) {
                const std::string_view part = ts_node_type(declarator);
                if (part == "function_declarator") {
                    return {};
                }
                if (part == "identifier" || part == "field_identifier") {
                    return source.substr(ts_node_start_byte(declarator),
                                         ts_node_end_byte(declarator) -
                                             ts_node_start_byte(declarator));
                }
                auto inner = ts_node_child_by_field_name(declarator, "declarator", 10);
                for (std::uint32_t i = 0;
                     ts_node_is_null(inner) && i < ts_node_named_child_count(declarator); ++i) {
                    const auto child = ts_node_named_child(declarator, i);
                    const std::string_view child_kind = ts_node_type(child);
                    if (child_kind.ends_with("declarator") || child_kind.ends_with("identifier")) {
                        inner = child;
                    }
                }
                declarator = inner;
            }
            return {};
        }
        parent = parse::parent_of(parent);
    }
    return {};
}

std::size_t cpp_pointer_depth(TSNode node) {
    for (auto parent = parse::parent_of(node); !ts_node_is_null(parent);
         parent = parse::parent_of(parent)) {
        const std::string_view kind = ts_node_type(parent);
        if (kind == "parameter_declaration" || kind == "declaration" ||
            kind == "field_declaration") {
            auto declarator = ts_node_child_by_field_name(parent, "declarator", 10);
            std::size_t depth = 0;
            while (!ts_node_is_null(declarator)) {
                const std::string_view part = ts_node_type(declarator);
                if (part == "function_declarator")
                    return 0;
                if (part == "pointer_declarator")
                    ++depth;
                auto inner = ts_node_child_by_field_name(declarator, "declarator", 10);
                for (std::uint32_t i = 0;
                     ts_node_is_null(inner) && i < ts_node_named_child_count(declarator); ++i) {
                    const auto child = ts_node_named_child(declarator, i);
                    const std::string_view child_kind = ts_node_type(child);
                    if (child_kind.ends_with("declarator") || child_kind.ends_with("identifier"))
                        inner = child;
                }
                declarator = inner;
            }
            return depth;
        }
        if (kind == "function_definition" || kind == "call_expression" ||
            kind == "template_argument_list" || kind == "template_parameter_list")
            return 0;
    }
    return 0;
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
            f.bindings.cpp_cv.push_back(
                f.refs.context[row] == RefContext::type ? binding_cv(names[row], source) : 4);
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
                add(name, type, scope, range.begin);
            }
            if (rules.declarations == DeclarationOrder::type_name) {
                auto name = declared_name_after(source, range.end);
                auto following = source.substr(range.end);
                following.remove_prefix(
                    std::min(following.find_first_not_of(" \t\r\n"), following.size()));
                if (cpp && name.empty() &&
                    (following.starts_with("const") || following.starts_with("volatile") ||
                     following.starts_with('*') || following.starts_with('&'))) {
                    name = cpp_declarator_name(names[i], source);
                }
                declared = name.empty() ? declared : name.data();
                if (cpp && !name.empty() && name.data() >= source.data() + range.end) {
                    type.append(cpp_pointer_depth(names[i]), '*');
                }
                add(name, type, scope, range.begin);
            } else if (rules.declarations == DeclarationOrder::name_type) {
                add(go_declared_name_before(source, range.begin), type, scope, range.begin);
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
