#include "cpp_paths.hpp"
#include "imports.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <variant>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;
using extract::Visibility;

bool interface_member(const FileRecord& record, std::uint32_t member) {
    const auto& defs = record.surface().defs;
    const auto owner = defs.parent[member];
    return owner != extract::kNone && defs.kind[owner] == DefKind::interface;
}

// JLS 8.4.8: a private member is not inherited, nor one another package does
// not see, nor an interface's static method.
bool inherits_jvm(const FileRecord& derived, const FileRecord& declaring, std::uint32_t member) {
    const auto& defs = declaring.surface().defs;
    if (declaring.language != "java") {
        return defs.visibility[member] != Visibility::private_;
    }
    const bool from_interface = interface_member(declaring, member);
    if (from_interface && defs.kind[member] == DefKind::method && declaring.is_static(member)) {
        return false;
    }
    const auto visibility = defs.visibility[member];
    return visibility == Visibility::public_ || visibility == Visibility::protected_ ||
           (visibility == Visibility::unspecified &&
            (from_interface || derived.package == declaring.package));
}

// C# record parameters: an inherited member stands for the positional property
// only when the derived record sees it as an instance member; a private one, a
// static one or an interface's leaves the property to the record.
bool supplies_property(const FileRecord& declaring, std::uint32_t member) {
    const auto visibility = declaring.surface().defs.visibility[member];
    return (visibility == Visibility::public_ || visibility == Visibility::protected_ ||
            visibility == Visibility::internal) &&
           !declaring.is_static(member) && !interface_member(declaring, member);
}

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

bool primitive(std::string_view type) {
    static constexpr std::array<std::string_view, 8> types{"boolean", "byte", "short", "char",
                                                           "int",     "long", "float", "double"};
    return std::ranges::find(types, type) != types.end();
}

// Platform types whose implicit source spelling has a known canonical name.
std::string_view java_lang_type(std::string_view name) {
    static constexpr std::array types{
        std::string_view{"java.lang.String"},  std::string_view{"java.lang.Object"},
        std::string_view{"java.lang.Class"},   std::string_view{"java.lang.CharSequence"},
        std::string_view{"java.lang.Integer"}, std::string_view{"java.lang.Long"},
        std::string_view{"java.lang.Double"},  std::string_view{"java.lang.Float"},
        std::string_view{"java.lang.Boolean"}, std::string_view{"java.lang.Character"},
        std::string_view{"java.lang.Byte"},    std::string_view{"java.lang.Short"}};
    const auto match = std::ranges::find_if(
        types, [&](std::string_view type) { return name == type || name == type.substr(10); });
    return match == types.end() ? std::string_view{} : *match;
}

std::string_view take_parameter(std::string_view& parameters) {
    const auto comma = parameters.find(',');
    const auto first = parameters.substr(0, comma);
    parameters.remove_prefix(comma == std::string_view::npos ? parameters.size() : comma + 1);
    return first;
}

} // namespace

bool Lookup::java_static_import_visible(SymRef member) const {
    const auto& declaring = rec(member.file);
    const auto visibility = declaring.surface().defs.visibility[member.def];
    return visibility == Visibility::public_ ||
           (visibility == Visibility::unspecified && interface_member(declaring, member.def)) ||
           (self_.package == declaring.package &&
            (visibility == Visibility::unspecified || visibility == Visibility::protected_));
}

std::vector<SymRef> Lookup::java_static_members(std::span<const FileId> files,
                                                std::string_view type, std::string_view name,
                                                extract::RefContext context) {
    const auto owner = consult(type.substr(type.rfind('.') + 1));
    const auto owner_visible = [&](FileId file, std::uint32_t row) {
        const auto& facts = rec(file).surface();
        for (; row != extract::kNone; row = facts.defs.parent[row]) {
            consult(facts.str(facts.defs.name[row]));
            if (!java_static_import_visible({file, row})) {
                return false;
            }
        }
        return true;
    };
    std::vector<SymRef> found;
    for (const auto file : files) {
        const auto& target = rec(file);
        for (const auto row : target.by_name.find(owner)) {
            ++ws_.candidates_examined;
            if (accepts(extract::RefContext::type, target.surface().defs.kind[row]) &&
                target.declares_import(type, row) && owner_visible(file, row)) {
                for (const auto member :
                     member_of({file, row}, name, context, member_depth_, true)) {
                    if (java_static_import_visible(member)) {
                        found.push_back(member);
                    }
                }
            }
        }
    }
    return found;
}

void Lookup::remove_shadowed_java_imports(std::span<const SymRef> named,
                                          std::vector<SymRef>& on_demand) {
    // JLS 6.4.1: a single static import shadows on-demand methods of the same signature.
    std::erase_if(on_demand, [&](SymRef candidate) {
        return std::ranges::any_of(named, [&](SymRef explicit_import) {
            return candidate == explicit_import || same_java_parameters(explicit_import, candidate);
        });
    });
}

bool Lookup::same_java_parameters(SymRef derived, SymRef inherited) {
    auto left = rec(derived.file).surface().static_parameters(derived.def);
    auto right = rec(inherited.file).surface().static_parameters(inherited.def);
    if (!left.starts_with('(') || !left.ends_with(')') || !right.starts_with('(') ||
        !right.ends_with(')')) {
        return false;
    }
    left = left.substr(1, left.size() - 2);
    right = right.substr(1, right.size() - 2);
    using TypeIdentity = std::variant<std::monostate, SymRef, std::string_view>;
    const auto named = [&](SymRef from, std::string_view name) -> TypeIdentity {
        const auto& scope = rec(from.file);
        Lookup there(ws_, from.file, scope.surface(), consulted_, stems_);
        there.member_depth_ = member_depth_;
        const auto outcome = there.by_name(name, RefContext::type, from.def);
        if (outcome.certain() && outcome.provenance == graph::Provenance::resolved) {
            return outcome.targets.front();
        }
        if (outcome.kind == Outcome::Kind::candidates || outcome.kind == Outcome::Kind::over_cap) {
            return {};
        }
        const auto sid = there.consult(name);
        const auto imports = scope.imports_by_name.find(sid);
        if (!imports.empty()) {
            if (imports.size() == 1 && scope.imports[imports.front()].external &&
                scope.imports[imports.front()].declaring_only) {
                return scope.surface().str(scope.surface().imports.spec[imports.front()]);
            }
            return {};
        }
        const auto platform = java_lang_type(name);
        if (platform.empty()) {
            return {};
        }
        if (platform == name) {
            return platform;
        }
        // Another on-demand import or a same-package declaration can shadow java.lang.
        if (std::ranges::any_of(scope.wildcard_imports,
                                [&](std::uint32_t row) {
                                    return scope.surface().str(scope.surface().imports.spec[row]) !=
                                           "java.lang.*";
                                }) ||
            std::ranges::any_of(ws_.names.by_name(sid), [&](const NameEntry& entry) {
                return entry.global && accepts(RefContext::type, entry.kind) &&
                       rec(entry.ref.file).package == scope.package;
            })) {
            return {};
        }
        return platform;
    };
    while (!left.empty() && !right.empty()) {
        const auto a = take_parameter(left);
        const auto b = take_parameter(right);
        const auto a_type = a.substr(0, a.find('['));
        const auto b_type = b.substr(0, b.find('['));
        if (a.substr(a_type.size()) != b.substr(b_type.size())) {
            return false;
        }
        if (primitive(a_type) || primitive(b_type)) {
            if (a_type != b_type) {
                return false;
            }
        } else {
            const auto a_named = named(derived, a_type);
            const auto b_named = named(inherited, b_type);
            if (std::holds_alternative<std::monostate>(a_named) || a_named != b_named) {
                return false;
            }
        }
    }
    return left.empty() && right.empty();
}

std::vector<SymRef> Lookup::direct_members(SymRef owner, std::string_view name, RefContext context,
                                           bool static_only) {
    const auto& o = rec(owner.file);
    const auto& defs = o.surface().defs;
    std::vector<SymRef> local;
    if (o.language == "java" || o.language == "kotlin" || (static_only && o.language == "csharp")) {
        for (const auto row : o.by_name.find(consult(name))) {
            ++ws_.candidates_examined;
            if (defs.parent[row] == owner.def && accepts(context, defs.kind[row]) &&
                (!static_only || o.is_static(row))) {
                local.push_back({owner.file, row});
            }
        }
        return local;
    }
    std::string q(o.surface().str(defs.qualified_name[owner.def]));
    q += o.sep;
    q += name;
    const auto qsid = ws_.strings.find(q);
    if (!qsid) {
        return {};
    }
    std::vector<SymRef> out_of_line;
    for (const auto& e : ws_.names.by_qname(*qsid)) {
        ++ws_.candidates_examined;
        if (e.family != o.family || (e.file_local && e.ref.file != owner.file) ||
            !accepts(context, e.kind) || (static_only && !rec(e.ref.file).is_static(e.ref.def))) {
            continue;
        }
        if (o.members_only) {
            const auto& facts = rec(e.ref.file).surface();
            if (in_class(facts, e.ref.def)) {
                if (SymRef{e.ref.file, facts.defs.parent[e.ref.def]} != owner) {
                    continue;
                }
            } else if (e.kind != DefKind::method ||
                       (e.ref.file != owner.file &&
                        defs.visibility[owner.def] == extract::Visibility::file)) {
                continue;
            }
        }
        (e.ref.file == owner.file ? local : out_of_line).push_back(e.ref);
    }
    if (!local.empty()) {
        return local;
    }
    if (o.language == "rust") {
        std::erase_if(out_of_line, [&](SymRef member) { return !rust_impl_of(member, owner); });
        return out_of_line;
    }
    // A member belongs to its own class declaration even when qualified names coincide.
    std::erase_if(out_of_line, [&](SymRef member) {
        const auto& target = rec(member.file);
        const auto& facts = target.surface();
        return std::ranges::any_of(target.by_name.find(o.def_name[owner.def]),
                                   [&](std::uint32_t row) {
                                       ++ws_.candidates_examined;
                                       return class_like(facts.defs.kind[row]) &&
                                              target.def_qname[row] == o.def_qname[owner.def];
                                   });
    });
    return out_of_line;
}

std::optional<SymRef> Lookup::proven_base(std::uint32_t ref) {
    // The one place a cycle of classes and bases has to come back to, in
    // every language. The bound is for a chain too long to be a hierarchy.
    constexpr std::size_t max_open = 64;

    class Open {
    public:
        Open(std::vector<std::uint64_t>& open, std::uint64_t key)
            : open_(open),
              entered_(open.size() < max_open && std::ranges::find(open, key) == open.end()) {
            if (entered_) {
                open_.push_back(key);
            }
        }

        Open(const Open&) = delete;
        Open& operator=(const Open&) = delete;
        Open(Open&&) = delete;
        Open& operator=(Open&&) = delete;

        ~Open() {
            if (entered_) {
                open_.pop_back(); // scopes nest, so the last one is this one's
            }
        }

        bool entered() const { return entered_; }

    private:
        std::vector<std::uint64_t>& open_;
        bool entered_;
    };

    const Open open(ws_.bases_open, (std::uint64_t{file_} << 32U) | ref);
    const auto base = open.entered() ? named_base(ref) : std::nullopt;
    if (base && self_.language == "cpp") {
        const auto& facts = rec(base->file).surface();
        if (cpp_specialized(facts.str(facts.defs.qualified_name[base->def]))) {
            return std::nullopt; // `Box<int>` may be one written out for `int`
        }
    }
    return base;
}

std::optional<SymRef> Lookup::named_base(std::uint32_t ref) {
    const auto& facts = self_.surface();
    const auto& refs = facts.refs;
    const auto name = facts.str(refs.name[ref]);
    const auto enclosing = refs.enclosing[ref];
    const auto qualifier = facts.str(refs.receiver[ref]);
    const bool ruby = self_.language == "ruby";
    if (qualifier.empty()) {
        auto provenance = graph::Provenance::resolved;
        at_ = refs.range[ref].bytes.begin;
        // A C++ base is named from the scope around the class: looked up
        // inside it, finding the base would need the base.
        const bool outside = self_.language == "cpp" && enclosing != extract::kNone;
        const auto base =
            type_named(name, outside ? facts.defs.parent[enclosing] : enclosing, provenance);
        // A Ruby constant is one name in the whole program: the only class
        // called that is proof enough.
        return provenance == graph::Provenance::resolved || ruby ? base : std::nullopt;
    }
    if (self_.language == "cpp" || ruby) {
        at_ = refs.range[ref].bytes.begin;
        auto provenance = graph::Provenance::resolved;
        return type_named(cpp_join(qualifier, name),
                          enclosing == extract::kNone ? enclosing : facts.defs.parent[enclosing],
                          provenance);
    }
    if (self_.language == "csharp") {
        // `Lib.Base(0)`: each enclosing namespace outward, as a short name is.
        at_ = refs.range[ref].bytes.begin;
        const auto o = detail::csharp_visible_type(ws_, self_,
                                                   std::string(qualifier) + "." + std::string(name),
                                                   extract::RefContext::type, enclosing);
        return o.certain() && o.provenance == graph::Provenance::resolved
                   ? std::optional(o.targets.front())
                   : std::nullopt;
    }
    if (self_.language != "python") {
        return std::nullopt;
    }
    const auto receiver = consult(qualifier);
    const auto scope = enclosing == extract::kNone ? enclosing : facts.defs.parent[enclosing];
    at_ = refs.range[ref].bytes.begin;
    std::vector<std::uint32_t> held;
    if (local(receiver, extract::RefContext::read, scope).kind != Outcome::Kind::none ||
        imports_in_view(receiver, scope, held).size() != 1) {
        return std::nullopt;
    }
    const auto base = imported_member(receiver, name, extract::RefContext::type, scope);
    if (!base.certain() || base.provenance != graph::Provenance::resolved) {
        return std::nullopt;
    }
    return base.targets.front();
}

std::vector<SymRef> Lookup::member_of(SymRef owner, std::string_view name, RefContext context,
                                      int depth, bool static_only) {
    auto found =
        find_member(owner, name, context, depth, static_only).value_or(std::vector<SymRef>{});
    keep_viable(found);
    return found;
}

std::optional<std::vector<SymRef>> Lookup::find_member(SymRef owner, std::string_view name,
                                                       RefContext context, int depth,
                                                       bool static_only) {
    if (rec(owner.file).language == "ruby") {
        return ruby_member(owner, name, context, depth);
    }
    // Bound long inheritance chains and cycles in incomplete source.
    constexpr int kMaxDepth = 4;
    if (depth > kMaxDepth) {
        return std::nullopt;
    }
    const auto& o = rec(owner.file);
    auto found = direct_members(owner, name, context, static_only);
    // Kotlin: the extensions written on exactly this class are of its table too, beside
    // the member it declares or inherits, which they never hide.
    std::vector<SymRef> extended;
    if (o.language == "kotlin" && !static_only) {
        auto own = receiver_members(owner, name, context);
        if (!own) {
            return std::nullopt;
        }
        extended = std::move(*own);
    }
    const auto with_extended = [&extended](std::vector<SymRef> members) {
        members.insert(members.end(), extended.begin(), extended.end());
        return members;
    };
    const std::size_t declared = found.size();
    const bool java_static = static_only && o.language == "java";
    const bool java_overloads = java_static && context == RefContext::call;
    // A C# record parameter handed to its base is the base's member when one has it.
    const bool handed = !found.empty() && std::ranges::all_of(found, [&](SymRef member) {
        return (rec(member.file).surface().defs.modifiers[member.def] &
                extract::modifier::handed) != 0;
    });
    if (!found.empty() && !java_overloads && !handed) {
        return with_extended(std::move(found));
    }
    // Resolve bases in the owner's scope, including inherited static overloads.
    Lookup there(ws_, owner.file, o.surface(), consulted_, stems_);
    there.member_depth_ = depth + 1;
    const auto parents = o.bases.find(owner.def);
    for (const auto r : parents) {
        const auto base = there.proven_base(r).value_or(owner);
        auto inherited =
            base != owner ? find_member(base, name, context, depth + 1, static_only) : std::nullopt;
        if (!inherited) {
            // An unavailable ancestor cannot erase the Java overloads we know.
            // For ordered lookup, an unknown earlier base may shadow later ones.
            if (java_overloads) {
                continue;
            }
            return std::nullopt;
        }
        if (o.language == "java" || o.language == "kotlin") {
            std::erase_if(*inherited, [&](SymRef member) {
                return !inherits_jvm(o, rec(member.file), member.def);
            });
        }
        if (handed) {
            std::erase_if(*inherited, [&](SymRef member) {
                return !supplies_property(rec(member.file), member.def);
            });
        }
        if (inherited->empty()) {
            continue;
        }
        if (java_overloads) {
            for (const auto member : *inherited) {
                if (std::ranges::none_of(std::span(found).first(declared), [&](SymRef local) {
                        return same_java_parameters(local, member);
                    })) {
                    found.push_back(member);
                }
            }
        } else {
            if (!ordered_python_member(o.language, parents.size(), base, *inherited)) {
                return std::nullopt;
            }
            return with_extended(std::move(*inherited));
        }
    }
    return with_extended(std::move(found));
}

} // namespace ulsp::analysis::resolve
