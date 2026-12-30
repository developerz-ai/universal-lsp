#include "bindings.hpp"

#include "analysis/extract/own_blocks.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "engine/core/error.hpp"
#include "import_scopes.hpp"
#include "lexical_hints.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <utility>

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

// The type in this file that `member`'s qualified name puts it in, or kNone.
std::uint32_t owner_row(const FileFacts& f, std::uint32_t member) {
    const auto qualified = f.str(f.defs.qualified_name[member]);
    const auto name = f.str(f.defs.name[member]);
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        const auto owner = f.str(f.defs.qualified_name[d]);
        if (owns_members(f.defs.kind[d]) && qualified.size() > owner.size() + name.size() &&
            qualified.starts_with(owner) && qualified.ends_with(name) &&
            qualified.substr(owner.size(), qualified.size() - owner.size() - name.size())
                    .find_first_not_of(".:") == std::string_view::npos) {
            return d;
        }
    }
    return kNone;
}

// The name of the type around definition `d`: that of a class it is in, or the one its
// qualified name puts it in (`Row::read` of an `impl Row`); empty: none.
std::string_view type_around(const FileFacts& f, std::uint32_t d) {
    for (; d != kNone; d = f.defs.parent[d]) {
        const auto name = f.str(f.defs.name[d]);
        if (names_type(f.defs.kind[d])) {
            return name;
        }
        const auto around = f.defs.parent[d];
        auto owner = f.str(f.defs.qualified_name[d]);
        owner.remove_suffix(std::min(name.size(), owner.size()));
        owner = owner.substr(0, owner.find_last_not_of(":.") + 1); // npos + 1 is 0
        if (!owner.empty() && (around == kNone || owner != f.str(f.defs.qualified_name[around]))) {
            return owner.substr(owner.find_last_of(":.") + 1);
        }
    }
    return {};
}

// `Foo` in TypeScript's `Foo[]`, `Foo<T>[]`, `Foo["key"]` and Swift's `[K: Foo]`
// (`K:` names no variable): what has the annotation is no Foo. From the tree: a
// comment may stand before the bracket.
bool element_of(TSNode type) {
    auto parent = parse::parent_of(type);
    const auto wraps = [](std::string_view kind) {
        return kind == "generic_type" || kind == "nested_type_identifier" || kind == "user_type";
    };
    while (!ts_node_is_null(parent) && wraps(ts_node_type(parent))) {
        parent = parse::parent_of(parent);
    }
    const std::string_view around = parse::type_of(parent);
    return around == "array_type" || around == "lookup_type" || around == "dictionary_type";
}

// `Foo` in Kotlin's `vararg x: Foo` and Python's `*x: Foo`, `**x: Foo`: the
// type of each element; the name holds them all. (Java's `Foo... x`, Go's
// `x ...Foo` and PHP's `Foo ...$x` bind no name to begin with.)
bool spread_of(TSNode type) {
    auto at = parse::parent_of(type);
    for (int hops = 0; hops < 3 && !ts_node_is_null(at); ++hops, at = parse::parent_of(at)) {
        const std::string_view kind = ts_node_type(at);
        if (kind == "parameter") {
            const auto before = parse::siblings_before(at);
            if (before.empty() ||
                std::string_view(ts_node_type(before.back())) != "parameter_modifiers") {
                return false;
            }
            for (const TSNode m : parse::named_children(before.back())) {
                if (ts_node_child_count(m) == 1 &&
                    std::string_view(ts_node_type(ts_node_child(m, 0))) == "vararg") {
                    return true;
                }
            }
            return false;
        }
        if (kind == "typed_parameter") {
            const auto first = ts_node_named_child(at, 0);
            const std::string_view spelled = parse::type_of(first);
            return spelled == "list_splat_pattern" || spelled == "dictionary_splat_pattern";
        }
    }
    return false;
}

// `Foo` in Rust's `Shape { name: Foo::new() }`: the start of a value's path, where
// `name: Foo` sets a field and declares no variable. A type is a `type_identifier`.
bool starts_value(TSNode type) {
    return std::string_view(ts_node_type(type)) == "identifier";
}

// `node` in C's `struct node *n`, which no typedef of that name is.
bool names_tag(TSNode type) {
    const auto parent = parse::parent_of(type);
    const std::string_view kind = parse::type_of(parent);
    return kind == "struct_specifier" || kind == "union_specifier" || kind == "enum_specifier";
}

/// Of the writes that say no type keeps those that leave their name without one:
/// another write of it says a type, and no declaration does.
void drop_moot_writes(FileFacts& f, std::vector<std::uint32_t>& made_by) {
    auto& b = f.bindings;
    std::map<std::pair<std::uint32_t, std::uint32_t>, bool> declared; // the typed names
    const auto key = [&](std::size_t i) { return std::pair{b.scope[i], b.name[i].offset}; };
    for (std::size_t i = 0; i < b.size(); ++i) {
        if (b.type[i].length != 0) {
            declared[key(i)] |= f.refs.context[made_by[i]] == RefContext::type;
        }
    }
    std::size_t kept = 0;
    for (std::size_t i = 0; i < b.size(); ++i) {
        const auto typed = declared.find(key(i));
        if (b.type[i].length == 0 && (typed == declared.end() || typed->second)) {
            continue;
        }
        b.name[kept] = b.name[i];
        b.type[kept] = b.type[i];
        b.scope[kept] = b.scope[i];
        made_by[kept++] = made_by[i];
    }
    b.name.resize(kept);
    b.type.resize(kept);
    b.scope.resize(kept);
    made_by.resize(kept);
}

} // namespace

std::vector<std::uint32_t>
bindings_into(FileFacts& f, std::string_view source, const ReceiverRules& rules,
              std::span<const std::uint32_t> members, std::span<const TSNode> names,
              std::span<const std::uint32_t> receivers_at, Interner& intern) {
    if (receivers_at.size() != f.refs.size()) {
        throw core::InvariantError("extract::bindings_into",
                                   std::to_string(receivers_at.size()) + " receiver places for " +
                                       std::to_string(f.refs.size()) + " references",
                                   "push one place per reference row, beside its name node");
    }
    const ConstructionSyntax construction{.type_call = rules.type_call,
                                          .literal = rules.literal,
                                          .any_case_literal = rules.any_case_literal,
                                          .new_method = rules.new_method};
    const bool c = f.language == "c";
    const bool cpp = f.language == "cpp";
    const bool rust = f.language == "rust";
    // `Self` names the type around it. Kept as a name it would be one that no file declares, and
    // what is called on the value another type's: no use, where there is one.
    const bool self_type = rust || f.language == "swift" || f.language == "python";
    std::vector<std::uint32_t> made_by;
    std::uint32_t row = 0; // the reference being read
    const auto bind = [&](std::string_view name, std::string_view type, std::uint32_t scope,
                          std::uint32_t at) {
        if (self_type && type == "Self") {
            type = type_around(f, f.refs.enclosing[row]);
        }
        const bool untyped =
            type.empty() && rules.agreeing_writes && f.refs.context[row] == RefContext::write;
        // `Till` of a `Till` says nothing that the name does not, but in C, where no type is
        // written before a `.` or a `->`: there it is what says that `node *node` is a variable.
        if (name.empty() || name == "_" || (type.empty() && !untyped) || (name == type && !c)) {
            return;
        }
        // Either view may point into f.strings, which interning the
        // other can reallocate: intern from copies.
        const std::string n(name);
        const std::string t(type);
        // One reference read once per name owning it (`List<T> a, b;`): one binding.
        const auto last = f.bindings.size() - 1;
        if (!made_by.empty() && f.refs.range[made_by.back()].bytes == f.refs.range[row].bytes &&
            f.str(f.bindings.name[last]) == n && f.str(f.bindings.type[last]) == t &&
            f.bindings.scope[last] == scope) {
            return;
        }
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
        if (scope != kNone && holds_value(f.defs.kind[scope])) {
            const auto member = scope;
            scope = f.defs.parent[scope];
            const bool of_type = f.defs.kind[member] == DefKind::field ||
                                 f.defs.qualified_name[member].length > f.defs.name[member].length;
            if (of_type) {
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
                while (scope != kNone && !owns_members(f.defs.kind[scope])) {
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
                while (fn != kNone && !callable(f.defs.kind[fn])) {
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
            // receiver when there is one, where it was read.
            const auto start = receivers_at[i];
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
            if ((rust && starts_value(names[i])) ||
                heads_own_block(f.refs, i) || // `defimpl Shop, for: Till` declares no `for`
                (f.language == "kotlin" && source.substr(range.end).starts_with('.'))) {
                break; // `x: acme.Shape` is no `acme`
            }
            std::string type(f.str(f.refs.name[i])); // outlives add()s that grow f.strings
            // `x: Foo`, or a qualified `x: a.b.Foo`: the annotation starts
            // where the qualifier does.
            auto start = range.begin;
            if (const auto q = static_cast<std::uint32_t>(receiver.size()) + 1;
                !receiver.empty() && receiver != "?" && start >= q &&
                source.substr(start - q, q) == std::string(receiver) + ".") {
                start -= q;
                if (f.language == "kotlin" || f.language == "java" || f.language == "csharp" ||
                    holds_scripts(f.language)) {
                    type.assign(source.substr(start, range.end - start));
                }
            }
            if (cpp && f.refs.receiver_is_path[i] != 0 && receiver != "?") {
                type.insert(0, std::string(receiver) + "::"); // `other::Store s` is no `Store`
            } else if (c && names_tag(names[i])) {
                type.insert(0, kTag);
            }
            if (const auto name = annotated_name_before(source, start);
                !name.empty() && (receiver.empty() || start != range.begin) &&
                !element_of(names[i]) && !spread_of(names[i]) && !union_type(source, range.end)) {
                add(name, type, scope, range.begin);
            }
            if (rules.declarations == DeclarationOrder::type_name) {
                const auto name = declared_name_after(source, range.end);
                declared = name.empty() ? declared : name.data();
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
        case RefContext::macro:
        case RefContext::association:
        case RefContext::constant: // `type: GET` is a hash pair, not an annotation
            break;
        }
    }
    if (rules.agreeing_writes) {
        drop_moot_writes(f, made_by);
    }
    return made_by;
}

} // namespace ulsp::analysis::extract::detail
