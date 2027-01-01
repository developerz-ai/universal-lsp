// Whether two Java methods of one name take the same, so that one of them overrides the other
// (JLS 8.4.2): each type is what its own file means by the name.
#include "lookup.hpp"
#include "overloads.hpp"
#include "package_paths.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <variant>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

using extract::RefContext;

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

/// The package that an import of `r` says `type` is of; empty: none names it.
std::string_view imported_from(const FileRecord& r, Sid type) {
    const auto rows = r.imports_by_name.find(type);
    if (rows.empty()) {
        return {};
    }
    const auto spec = r.surface().str(r.surface().imports.spec[rows.front()]);
    return spec.substr(0, spec.rfind('.'));
}

/// The packages that `r` opens, `java.util` of `import java.util.*;`, sorted.
std::vector<std::string_view> opened(const FileRecord& r) {
    std::vector<std::string_view> out;
    for (const auto row : r.wildcard_imports) {
        const auto spec = r.surface().str(r.surface().imports.spec[row]);
        if (!spec.starts_with("static ") && spec.ends_with(".*")) {
            out.push_back(spec.substr(0, spec.size() - 2));
        }
    }
    std::ranges::sort(out);
    const auto again = std::ranges::unique(out);
    out.erase(again.begin(), again.end());
    return out;
}

/// Whether `type`, which both files spell so and neither has here, is of one package for certain:
/// they look for it in the same ones, or an import names it. Two that are open both and have it are
/// an error (JLS 6.5.5.1), but which of them has it nothing says.
bool of_one_package(StringPool& strings, const FileRecord& a, const FileRecord& b,
                    std::string_view type) {
    const auto name = strings.find(type);
    const auto from = name ? imported_from(a, *name) : std::string_view{};
    const auto other = name ? imported_from(b, *name) : std::string_view{};
    if (!from.empty() && !other.empty()) {
        return from == other;
    }
    const auto packages = opened(a);
    const auto others = opened(b);
    if (from.empty() && other.empty()) {
        // What their own package has comes before what one of them opens.
        return packages == others ||
               (a.package == b.package && (packages.empty() || others.empty()));
    }
    const auto said = from.empty() ? other : from;
    const auto& open = from.empty() ? packages : others;
    const auto& untold = from.empty() ? a : b;
    return said == "java.lang" || said == strings.str(untold.package) ||
           std::ranges::find(open, said) != open.end();
}

/// Whether `type` in the head of method `def` is the variable of a class, `T` of `class Box<T>`:
/// the facts have no reference to one (Collector::type_parameter).
bool type_variable(const FileRecord& r, std::uint32_t def, std::string_view type) {
    const auto facts = r.source->full();
    const auto& refs = facts->refs;
    const auto within = facts->defs.range[def].bytes;
    const auto begin = [](const extract::Range& range) { return range.bytes.begin; };
    const auto first = std::ranges::lower_bound(refs.range, within.begin, {}, begin);
    for (auto row = static_cast<std::size_t>(first - refs.range.begin());
         row < refs.size() && begin(refs.range[row]) < within.end; ++row) {
        if (refs.context[row] == RefContext::type && facts->str(refs.name[row]) == type) {
            return false;
        }
    }
    return true;
}

} // namespace

bool Overloads::java_spells_one(SymRef own, SymRef member) const {
    const auto meant = [&](SymRef from, std::string_view type) {
        Lookup there(in_.ws_, from.file, in_.rec(from.file).surface(), in_.consulted_, in_.stems_);
        const auto o = there.by_name(type, RefContext::type, from.def);
        return o.certain() && o.provenance == graph::Provenance::resolved
                   ? std::optional(o.targets.front())
                   : std::nullopt;
    };
    auto list = in_.rec(own.file).surface().parameters_of(own.def);
    if (list.size() < 2) {
        return false;
    }
    list = list.substr(1, list.size() - 2);
    while (!list.empty()) {
        const auto each = take_parameter(list);
        const auto type = each.substr(0, each.find('['));
        if (primitive(type) || type.find('.') != std::string_view::npos) {
            continue;
        }
        const auto here = meant(own, type);
        const auto there = meant(member, type);
        const auto& mine = in_.rec(own.file);
        const auto& its = in_.rec(member.file);
        const bool one = here || there ? here == there
                                       : !java_lang_type(type).empty() ||
                                             of_one_package(in_.ws_.strings, mine, its, type) ||
                                             (type_variable(mine, own.def, type) &&
                                              type_variable(its, member.def, type));
        if (!one) {
            return false;
        }
    }
    return true;
}

Tri Lookup::same_java_parameters(SymRef derived, SymRef inherited) {
    ws_.candidates_examined.step(); // asked of every two
    auto left = rec(derived.file).surface().parameters_of(derived.def);
    auto right = rec(inherited.file).surface().parameters_of(inherited.def);
    if (left.empty() || right.empty()) {
        return Tri::maybe;
    }
    if (std::ranges::count(left, ',') != std::ranges::count(right, ',') ||
        (left == "()") != (right == "()")) {
        return Tri::no;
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
            if (name.find('.') == std::string_view::npos) {
                return {};
            }
            const auto whole = PackagePaths(there).type(name, from.def);
            if (whole.certain() && whole.provenance == graph::Provenance::resolved) {
                return whole.targets.front();
            }
            // Of a package that is not here, as `import java.util.List;` says it too.
            return whole.kind == Outcome::Kind::parked ? TypeIdentity(name) : TypeIdentity{};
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
    auto same = Tri::yes;
    while (!left.empty()) {
        const auto a = take_parameter(left);
        const auto b = take_parameter(right);
        if (primitive(a) != primitive(b)) {
            return Tri::no; // no class, array or type parameter is an `int`, whatever it names
        }
        const auto a_type = a.substr(0, a.find('['));
        const auto b_type = b.substr(0, b.find('['));
        const bool dimensions = a.substr(a_type.size()) == b.substr(b_type.size());
        if (primitive(a_type) && primitive(b_type)) {
            if (a_type != b_type || !dimensions) {
                return Tri::no;
            }
            continue;
        }
        const auto a_named = primitive(a_type) ? TypeIdentity(a_type) : named(derived, a_type);
        const auto b_named = primitive(b_type) ? TypeIdentity(b_type) : named(inherited, b_type);
        if (std::holds_alternative<std::monostate>(a_named) ||
            std::holds_alternative<std::monostate>(b_named)) {
            same = Tri::maybe; // a type parameter stands for any type, an array's too
        } else if (a_named != b_named || !dimensions) {
            return Tri::no;
        }
    }
    return same;
}

} // namespace ulsp::analysis::resolve
