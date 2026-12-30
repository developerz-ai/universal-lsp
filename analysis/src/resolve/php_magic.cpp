#include "php_magic.hpp"

#include "records.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::kNone;

namespace {

/// `Illuminate\Database\Eloquent\Model`, that of a package for another database
/// (`MongoDB\Laravel\Eloquent\Model`), and what Laravel builds on them.
bool runs_what_is_read(std::string_view type) {
    static constexpr std::array types{
        std::string_view{"Illuminate\\Foundation\\Auth\\User"},
        std::string_view{"Illuminate\\Database\\Eloquent\\Relations\\Pivot"},
        std::string_view{"Illuminate\\Database\\Eloquent\\Relations\\MorphPivot"},
        std::string_view{"Illuminate\\Database\\Eloquent\\Collection"},
        std::string_view{"Illuminate\\Support\\Collection"},
        std::string_view{"Illuminate\\Support\\LazyCollection"},
        std::string_view{"Illuminate\\Support\\Traits\\EnumeratesValues"}};
    return type.ends_with("\\Eloquent\\Model") || std::ranges::find(types, type) != types.end();
}

} // namespace

bool PhpMagic::runs(SymRef method) const {
    const auto owner = in_.rec(method.file).surface().defs.parent[method.def];
    if (owner == kNone) {
        return false;
    }
    std::vector<SymRef> classes{{method.file, owner}};
    for (std::size_t i = 0; i < classes.size() && i < std::size_t{kDeepestBase}; ++i) {
        in_.ws_.candidates_examined.step(); // a class asked
        const auto at = classes[i];
        const auto& record = in_.rec(at.file);
        const auto& facts = record.surface();
        if (runs_what_is_read(facts.str(facts.defs.qualified_name[at.def]))) {
            return true;
        }
        Lookup there(in_.ws_, at.file, facts, in_.consulted_, in_.stems_);
        for (const auto row : record.bases.find(at.def)) {
            const auto base = there.proven_base(row);
            if (base && std::ranges::find(classes, *base) == classes.end()) {
                classes.push_back(*base);
            } else if (const auto written = record.base(row);
                       !base && runs_what_is_read(there.php_whole(written.name, at.def))) {
                return true;
            }
        }
    }
    return false;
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
    o.demote_if([&](SymRef target) {
        return target.def != kNone &&
               extract::callable(in_.rec(target.file).surface().defs.kind[target.def]) &&
               !runs(target);
    });
}

} // namespace ulsp::analysis::resolve
