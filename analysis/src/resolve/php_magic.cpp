#include "php_magic.hpp"

#include "analysis/extract/type_hints.hpp"
#include "asked.hpp"
#include "base_order.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"
#include "wrappers.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace ulsp::analysis::resolve {

using extract::kNone;

namespace {

/// Laravel's own, by their whole names: a class of the project may be an `App\Eloquent\Model`. Of
/// the packages for other databases those whose model is built on Laravel's.
bool runs_what_is_read(std::string_view type) {
    static constexpr std::array types{
        std::string_view{"Illuminate\\Database\\Eloquent\\Model"},
        std::string_view{"MongoDB\\Laravel\\Eloquent\\Model"},
        std::string_view{"Jenssegers\\Mongodb\\Eloquent\\Model"},
        std::string_view{"Illuminate\\Foundation\\Auth\\User"},
        std::string_view{"Illuminate\\Database\\Eloquent\\Relations\\Pivot"},
        std::string_view{"Illuminate\\Database\\Eloquent\\Relations\\MorphPivot"},
        std::string_view{"Illuminate\\Database\\Eloquent\\Collection"},
        std::string_view{"Illuminate\\Support\\Collection"},
        std::string_view{"Illuminate\\Support\\LazyCollection"},
        std::string_view{"Illuminate\\Support\\Traits\\EnumeratesValues"}};
    return std::ranges::find(types, type) != types.end();
}

} // namespace

std::optional<SymRef> PhpMagic::read_on(std::uint32_t ref) const {
    const auto& refs = in_.facts_.refs;
    const auto enclosing = scope_of(in_.facts_, ref);
    if (in_.facts_.str(refs.receiver[ref]) == "$this") {
        return in_.owner_of(enclosing);
    }
    const auto via = refs.receiver_via[ref];
    if (via == extract::TypeVia::none) {
        return std::nullopt;
    }
    const TypeIn here{.type = {}, .file = in_.file_, .enclosing = enclosing, .at = in_.at_};
    const auto text = extract::held(in_.facts_.str(refs.receiver_type[ref])).type;
    const auto type = via == extract::TypeVia::type
                          ? std::optional(Wrappers::read(text, here))
                          : in_.follow(text, here, via == extract::TypeVia::call_result);
    if (!type) {
        return std::nullopt;
    }
    auto proven = graph::Provenance::resolved;
    Lookup there(in_.ws_, type->file, in_.rec(type->file).surface(), in_.consulted_, in_.stems_);
    const auto cls = there.type_in(*type, proven);
    return proven == graph::Provenance::resolved ? cls : std::nullopt;
}

std::optional<bool> PhpMagic::runs(SymRef cls, int depth, FlatSet<std::uint64_t>& asked) const {
    if (depth > kDeepestBase || !asked.insert(std::uint64_t{cls.file} << 32U | cls.def).second) {
        return std::nullopt;
    }
    in_.ws_.candidates_examined.step(); // a class asked
    const auto& record = in_.rec(cls.file);
    const auto& facts = record.surface();
    if (runs_what_is_read(facts.str(facts.defs.qualified_name[cls.def]))) {
        return true;
    }
    if (!in_.direct_members(cls, "__get", extract::RefContext::call, false).empty()) {
        return false;
    }
    Lookup there(in_.ws_, cls.file, facts, in_.consulted_, in_.stems_);
    for (const auto row : BaseOrder(in_, cls).rows()) {
        if (const auto base = there.proven_base(row)) {
            if (const auto told = runs(*base, depth + 1, asked)) {
                return told;
            }
        } else if (runs_what_is_read(there.php_whole(record.base(row).name, cls.def))) {
            return true;
        }
    }
    return std::nullopt;
}

void PhpMagic::doubt(Outcome& o, std::uint32_t ref) const {
    // Of several that have the name it is a guess already. To ask till the first that does not run
    // would have the file wait for what that one is built on, by which of their files came first.
    // The methods of a closed set are of one class.
    if (!o.certain() && !o.closed) {
        return;
    }
    if (reading_of(in_.facts_, ref, in_.self_.language) != Reading::value ||
        in_.self_.language != "php" || in_.facts_.refs.receiver_is_path[ref] != 0) {
        return;
    }
    const auto method = std::ranges::find_if(o.targets, [&](SymRef target) {
        return target.def != kNone &&
               extract::callable(in_.rec(target.file).surface().defs.kind[target.def]);
    });
    if (method == o.targets.end()) {
        return;
    }
    // Where nothing tells the class of the object it is that of the method, or one below it.
    const auto owner = in_.rec(method->file).surface().defs.parent[method->def];
    const auto object = read_on(ref);
    FlatSet<std::uint64_t> asked;
    const bool proven =
        (object || owner != kNone) &&
        runs(object.value_or(SymRef{method->file, owner}), 0, asked).value_or(false);
    if (!proven) {
        o.demote();
    }
}

} // namespace ulsp::analysis::resolve
