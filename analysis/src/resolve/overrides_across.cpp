// A method of one language that overrides one of another whose files share its packages
// (shared_packages.hpp): `override fun run(n: Int)` over Java's `void run(int n)`, and Java's
// `getName()` over Kotlin's `val name`. The parameters are compared as the names that the
// plugin's `receivers.elsewhere.types` gives them there.
#include "analysis/resolve/accessors.hpp"
#include "override_types.hpp"
#include "overrides.hpp"
#include "shared_packages.hpp"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// `type` as a class file has it, `String` for `String?` and `List` for `List<String>`; empty
/// when it is no plain name.
std::string_view erased(std::string_view type) {
    while (type.ends_with('?')) {
        type.remove_suffix(1);
    }
    if (type.ends_with('>')) {
        type = type.substr(0, type.find('<'));
    }
    const auto name = type.substr(0, type.find('['));
    return !name.empty() && std::ranges::all_of(name, type_word) ? type : std::string_view{};
}

/// What the others of `record`'s family call its `type`; its own name where nothing says.
std::vector<std::string_view> called(const FileRecord& record, std::string_view type) {
    for (const auto& each : record.elsewhere->types) {
        if (each.name == type) {
            return {each.names.begin(), each.names.end()};
        }
    }
    return {type};
}

/// Some type of `record`'s language is called `type` by the others.
bool known(const FileRecord& record, std::string_view type) {
    return std::ranges::any_of(record.elsewhere->types, [&](const auto& each) {
        return each.name == type || std::ranges::find(each.names, type) != each.names.end();
    });
}

} // namespace

Tri Overrides::same_type_across(SymRef own, std::string_view a, SymRef base, std::string_view b) {
    const auto left = erased(a);
    const auto right = erased(b);
    if (left.empty() || right.empty()) {
        return Tri::maybe;
    }
    const auto mine = called(self_, left);
    const auto theirs = called(rec(base.file), right);
    const bool alike = std::ranges::any_of(mine, [&](std::string_view name) {
        return std::ranges::find(theirs, name) != theirs.end();
    });
    const auto told = [&](std::string_view type) {
        return known(self_, type) || known(rec(base.file), type);
    };
    if (told(left) && told(right)) {
        return alike ? Tri::yes : Tri::no;
    }
    if (left.find('[') != std::string_view::npos || right.find('[') != std::string_view::npos) {
        return Tri::maybe;
    }
    return alike ? same_name(own, base, left) : same_type(own, left, base, right);
}

Tri Overrides::same_across(SymRef own, SymRef base) {
    auto left = facts_.parameters_of(own.def);
    auto right = rec(base.file).surface().parameters_of(base.def);
    if (left.size() < 2 || right.size() < 2) {
        return Tri::maybe;
    }
    left = left.substr(1, left.size() - 2);
    right = right.substr(1, right.size() - 2);
    if (count_types(left) != count_types(right)) {
        return Tri::no;
    }
    auto same = Tri::yes;
    while (!left.empty() && same != Tri::no) {
        const auto a = take_type(left);
        const auto b = take_type(right);
        same = tri_min(same, same_type_across(own, a, base, b));
    }
    return same;
}

void Overrides::of_properties(SymRef cls, Sid name, const std::vector<std::uint32_t>& own) {
    if (!ws_.names.mixed(self_.family) || self_.elsewhere->accessors) {
        return;
    }
    const auto method = ws_.strings.str(name);
    std::vector<std::uint32_t> accessors;
    const bool writes = names_setter(method);
    std::ranges::copy_if(own, std::back_inserter(accessors), [&](std::uint32_t def) {
        const auto said = facts_.parameters_of(def);
        return writes ? said.size() > 2 && count_types(said.substr(1, said.size() - 2)) == 1
                      : said == "()";
    });
    if (accessors.empty() || accessors.size() > kMostOverloads) {
        return;
    }
    for (const auto& property : properties_of(method)) {
        const auto called = ws_.strings.intern(property);
        lookup_.consulted_.insert(called);
        if (ws_.names.by_name(called).empty()) {
            continue;
        }
        Asking asking{
            .cls = cls, .name = called, .own = accessors, .asked = {}, .found = {}, .of = true};
        above(asking, cls, ~std::uint64_t{0} >> (kMostOverloads - accessors.size()));
        settle(asking);
    }
}

bool Overrides::accesses(SymRef property) const {
    const auto& there = rec(property.file);
    const auto& defs = there.surface().defs;
    const auto kind = defs.kind[property.def];
    return shares_packages(self_, there) && there.elsewhere->accessors &&
           extract::holds_value(kind) && kind != extract::DefKind::enum_member &&
           defs.visibility[property.def] != extract::Visibility::private_;
}

} // namespace ulsp::analysis::resolve
