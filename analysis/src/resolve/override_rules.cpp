// What of a base a method can override, by language, and whether two methods of one name
// take the same parameters. An answer is `yes` only where the two files name the same types.
#include "analysis/parse/language_registry.hpp"
#include "overloads.hpp"
#include "override_types.hpp"
#include "overrides.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <span>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using extract::Visibility;
namespace modifier = extract::modifier;

namespace {

using By = OverrideRule::By;

OverrideRule rule_of(std::string_view language) {
    static constexpr std::array kByName{
        std::string_view{"javascript"}, std::string_view{"typescript"}, std::string_view{"tsx"},
        std::string_view{"vue"},        std::string_view{"svelte"},     std::string_view{"astro"}};
    if (std::ranges::find(kByName, language) != kByName.end()) {
        return {.by = By::name, .fields = true, .statics = true, .objects = true};
    }
    if (language == "python" || language == "php" || language == "ruby" || language == "dart" ||
        language == "gdscript") {
        return {.by = By::name, .statics = true};
    }
    if (language == "java" || language == "cpp") {
        return {.by = By::signature};
    }
    if (language == "kotlin") {
        return {.by = By::signature, .fields = true, .marked = true};
    }
    if (language == "csharp") {
        return {.by = By::signature, .fields = true, .marked = true, .protocols = true};
    }
    if (language == "swift") {
        return {.by = By::signature,
                .fields = true,
                .statics = true,
                .marked = true,
                .protocols = true};
    }
    return {};
}

bool property(DefKind kind) {
    return extract::holds_value(kind) && kind != DefKind::enum_member;
}

/// Python's `__x`, JavaScript's `#x`: each class has its own.
bool of_one_class(std::string_view language, std::string_view name) {
    return language == "python" ? name.starts_with("__") && !name.ends_with("__")
                                : name.starts_with('#');
}

/// `private` keeps a method out of a subclass's sight, but in Python, where it is a habit, in
/// C++, where a private virtual function is overridden like any other, and in Ruby, where it says
/// how the method may be called.
bool hides_private(std::string_view language) {
    return language != "python" && language != "cpp" && language != "ruby";
}

/// `T`, `TKey`: what it stands for is said where the class is named as a base.
bool type_parameter(std::string_view name) {
    const auto upper = [&](std::size_t i) {
        return std::isupper(static_cast<unsigned char>(name[i])) != 0;
    };
    return upper(0) && (name.size() == 1 || (name[0] == 'T' && upper(1)));
}

/// What has to be the same word for word: C#'s `ref`, Kotlin's `vararg`, Swift's label.
std::pair<std::string_view, std::string_view> manner(std::string_view language,
                                                     std::string_view parameter) {
    if (language == "swift") {
        const auto colon = parameter.find(':');
        return {parameter.substr(0, colon + 1), parameter.substr(colon + 1)};
    }
    for (const std::string_view how : {"ref ", "out ", "in ", "vararg "}) {
        if (parameter.starts_with(how)) {
            return {how, parameter.substr(how.size())};
        }
    }
    return {{}, parameter};
}

} // namespace

bool built_in(std::string_view type) {
    static constexpr auto kTypes = std::to_array<std::string_view>(
        {"Any",    "Bool",  "Boolean", "Byte",  "Char",  "Character", "Double",  "Float",
         "Int",    "Int16", "Int32",   "Int64", "Int8",  "Long",      "Short",   "String",
         "UInt",   "Unit",  "Void",    "bool",  "byte",  "char",      "decimal", "double",
         "float",  "int",   "long",    "nint",  "nuint", "object",    "sbyte",   "short",
         "string", "uint",  "ulong",   "ushort"});
    return std::ranges::find(kTypes, type) != kTypes.end();
}

bool array_type(std::string_view type) {
    return type.starts_with('[') || type.ends_with(']');
}

bool type_word(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return c == '_' || c == '.' || byte >= 0x80 || std::isalnum(byte) != 0;
}

std::string_view take_type(std::string_view& list) {
    int depth = 0;
    std::size_t i = 0;
    for (; i < list.size() && (depth != 0 || list[i] != ','); ++i) {
        const char c = list[i];
        if (c == '(' || c == '[' || c == '{' || c == '<') {
            ++depth;
        } else if (c == ')' || c == ']' || c == '}' ||
                   (c == '>' && (i == 0 || list[i - 1] != '-'))) {
            depth = std::max(depth - 1, 0); // broken code closes what it did not open
        }
    }
    const auto first = list.substr(0, i);
    list.remove_prefix(std::min(i + 1, list.size()));
    return first;
}

std::size_t count_types(std::string_view list) {
    std::size_t out = 0;
    for (; !list.empty(); ++out) {
        (void)take_type(list);
    }
    return out;
}

Overrides::Overrides(Workspace& ws, FileId file, Lookup& lookup, std::vector<ResolvedEdge>& out)
    : ws_(ws), file_(file), lookup_(lookup), self_(ws.records[file]), facts_(self_.surface()),
      out_(out), language_(ws.languages.find(self_.language)), rule_(rule_of(self_.language)) {}

std::optional<std::uint32_t> Overrides::written_accessor(std::uint32_t component) const {
    const auto& defs = facts_.defs;
    for (const auto row : self_.by_name.find(self_.def_name[component])) {
        if (defs.parent[row] == defs.parent[component] && extract::callable(defs.kind[row]) &&
            takes_no_arguments(self_, row)) {
            return row;
        }
    }
    return std::nullopt;
}

bool Overrides::is_accessor(std::uint32_t def) const {
    return makes_accessor(self_, def) && !written_accessor(def);
}

bool Overrides::may_override(std::uint32_t def) const {
    const auto& defs = facts_.defs;
    const auto modifiers = defs.modifiers[def];
    if (!(extract::callable(defs.kind[def]) || is_accessor(def) ||
          (rule_.fields && property(defs.kind[def]))) ||
        (modifiers & (modifier::receiver | modifier::handed)) != 0 ||
        (self_.is_static(def) && !rule_.statics) ||
        (defs.visibility[def] == Visibility::private_ && hides_private(self_.language)) ||
        (rule_.marked && !rule_.protocols && (modifiers & modifier::override_) == 0)) {
        return false;
    }
    const auto parent = defs.parent[def];
    if (parent == kNone) { // `extension Fake: Port { func step() {} }`
        return self_.language == "swift" && extract::is_member(facts_, def);
    }
    if (!extract::names_type(defs.kind[parent]) ||
        (self_.language == "csharp" && defs.kind[parent] == DefKind::interface)) {
        return false; // C#: another interface's method of the name is another method
    }
    const auto name = facts_.str(defs.name[def]);
    return !name.starts_with('~') && !of_one_class(self_.language, name) &&
           (language_ == nullptr || !language_->constructs(name, facts_.str(defs.name[parent])));
}

bool Overrides::may_be_overridden(SymRef own, SymRef base) const {
    const auto& mine = facts_.defs;
    const auto& there = rec(base.file);
    const auto& defs = there.surface().defs;
    const auto modifiers = defs.modifiers[base.def];
    const auto visibility = defs.visibility[base.def];
    const auto kind = defs.kind[base.def];
    // In JavaScript a method is a property that holds a function.
    const bool one_slot =
        self_.unseen_names == extract::UnseenNames::es_module ||
        (extract::callable(mine.kind[own.def]) || is_accessor(own.def)) == extract::callable(kind);
    if (!(extract::callable(kind) || (rule_.fields && property(kind))) || !one_slot ||
        (modifiers & (modifier::receiver | modifier::handed | modifier::final_)) != 0 ||
        (visibility == Visibility::private_ && hides_private(self_.language)) ||
        (self_.language != "python" && there.is_static(base.def) != self_.is_static(own.def))) {
        return false;
    }
    const bool asked = defs.kind[defs.parent[base.def]] == DefKind::interface;
    if (package_only(there, base.def) && there.package != self_.package) {
        return false; // its package's alone
    }
    // C#: `public`, or `void IPort.Step()`, which says no visibility.
    return !rule_.marked || (mine.modifiers[own.def] & modifier::override_) != 0 ||
           (asked &&
            (self_.language != "csharp" || mine.visibility[own.def] == Visibility::public_ ||
             mine.visibility[own.def] == Visibility::unspecified));
}

Tri Overrides::same(SymRef own, SymRef base) {
    if (rule_.by == By::name) {
        return Tri::yes;
    }
    if (rule_.by == By::word) {
        return Tri::maybe;
    }
    if (makes_accessor(self_, own.def)) {
        const auto& there = rec(base.file);
        return takes_no_arguments(there, base.def)                  ? Tri::yes
               : there.surface().parameters_of(base.def).size() < 2 ? Tri::maybe
                                                                    : Tri::no;
    }
    if (!extract::callable(facts_.defs.kind[own.def])) {
        return Tri::yes; // a property takes nothing
    }
    ws_.candidates_examined.step(); // of every two
    if (shares_packages(self_, rec(base.file))) {
        return same_across(own, base);
    }
    if (self_.language == "cpp") {
        return cpp_same_parameters(facts_, own.def, rec(base.file).surface(), base.def);
    }
    return self_.language == "java" ? lookup_.same_java_parameters(own, base)
                                    : same_parameters(own, base);
}

Tri Overrides::same_parameters(SymRef own, SymRef base) {
    auto left = facts_.parameters_of(own.def);
    auto right = rec(base.file).surface().parameters_of(base.def);
    if (left.size() < 2 || right.size() < 2) {
        return Tri::maybe; // not plainly said
    }
    left = left.substr(1, left.size() - 2);
    right = right.substr(1, right.size() - 2);
    if (count_types(left) != count_types(right)) {
        return Tri::no;
    }
    auto same = Tri::yes;
    while (!left.empty() && same != Tri::no) {
        const auto [how, type] = manner(self_.language, take_type(left));
        const auto [its_how, its_type] = manner(self_.language, take_type(right));
        same = how == its_how ? tri_min(same, same_type(own, type, base, its_type)) : Tri::no;
    }
    return same;
}

Tri Overrides::same_type(SymRef own, std::string_view a, SymRef base, std::string_view b) {
    const auto plain = [](std::string_view type) { return std::ranges::all_of(type, type_word); };
    if (a != b) {
        if (built_in(a) && built_in(b)) {
            return Tri::no;
        }
        // An alias, a type parameter, `string?` for `string`: only two classes are two.
        const auto named = [&](SymRef at, std::string_view type) -> std::optional<SymRef> {
            if (!plain(type) || type.empty() || type_parameter(type)) {
                return std::nullopt;
            }
            Lookup there(ws_, at.file, rec(at.file).surface(), lookup_.consulted_, lookup_.stems_);
            const auto o = there.types_named(type, at.def);
            return o.certain() &&
                           rec(o.targets.front().file).surface().defs.kind[o.targets.front().def] !=
                               DefKind::type
                       ? std::optional(o.targets.front())
                       : std::nullopt;
        };
        if (array_type(a) != array_type(b)) {
            const bool class_a = array_type(b) && (built_in(a) || named(own, a));
            const bool class_b = array_type(a) && (built_in(b) || named(base, b));
            return class_a || class_b ? Tri::no : Tri::maybe;
        }
        const auto left = named(own, a);
        const auto right = left ? named(base, b) : std::nullopt;
        return left && right && *left != *right ? Tri::no : Tri::maybe;
    }
    auto same = Tri::yes;
    for (std::size_t i = 0; i < a.size() && same != Tri::no; ++i) {
        const auto from = i;
        while (i < a.size() && type_word(a[i])) {
            ++i;
        }
        if (from < i) {
            same = tri_min(same, same_name(own, base, a.substr(from, i - from)));
        }
    }
    return same;
}

/// `type`, spelled so in both files, is one type in both.
Tri Overrides::same_name(SymRef own, SymRef base, std::string_view type) {
    if (built_in(type) || own.file == base.file) {
        return type_parameter(type) ? Tri::maybe : Tri::yes;
    }
    if (type_parameter(type)) {
        return Tri::maybe;
    }
    const auto named = [&](SymRef at) {
        Lookup there(ws_, at.file, rec(at.file).surface(), lookup_.consulted_, lookup_.stems_);
        return there.types_named(type, at.def);
    };
    const auto left = named(own);
    const auto right = named(base);
    if (left.certain() && right.certain()) {
        return left.targets == right.targets ? Tri::yes : Tri::no;
    }
    // Neither is of this workspace: one name for one type of a library.
    return left.found() || right.found() ? Tri::maybe : Tri::yes;
}

} // namespace ulsp::analysis::resolve
