// Node goes through the conditions of a name in the order of the file, into each that is met, and
// takes the first target that it comes to. Which of the project's own are met a tsconfig says; of
// `import`, `require` and the like nobody here knows it. So a target is out where another one is
// before it under no condition that it is not under itself: whatever is met, Node takes that one.
// Of those that are left Node takes each in some case, and it is a guess which one is meant.
#include "package_targets.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

/// Conditions nested deeper name no target: Node's own nest two or three, and a
/// file that nests a hundred thousand must not recurse the stack away.
constexpr int kMaxConditions = 16;

/// Each target of a name is looked for in each import of it.
constexpr std::size_t kMaxTargets = 32;

/// The conditions that Node and TypeScript know by themselves, in the order in which a tree of
/// sources is most likely to have the file. `default` is always met.
constexpr std::array kConditions{std::string_view{"source"},  std::string_view{"import"},
                                 std::string_view{"default"}, std::string_view{"require"},
                                 std::string_view{"types"},   std::string_view{"node"}};
constexpr std::ptrdiff_t kDefault = 2;
static_assert(kConditions.at(kDefault) == "default");

std::string_view str(yyjson_val* v) {
    return yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v))
                            : std::string_view{};
}

/// Whether every one of `some` is among `all`.
bool within(const std::vector<std::string>& some, const std::vector<std::string>& all) {
    return some.size() <= all.size() && std::ranges::all_of(some, [&](const std::string& each) {
               return std::ranges::find(all, each) != all.end();
           });
}

class Reader {
public:
    std::vector<PackageTarget> read(yyjson_val* v) && {
        walk(v, 0);
        std::erase_if(kept_, [](const PackageTarget& t) { return t.path.empty(); });
        return std::move(kept_);
    }

private:
    void walk(yyjson_val* v, int depth) {
        const bool list = yyjson_is_arr(v) && yyjson_arr_size(v) > 0; // the first that leads on
        if (!list && !yyjson_is_obj(v)) {
            keep(str(v)); // `null` as well, which takes the name away and ends the search
            return;
        }
        if (depth == kMaxConditions) {
            return;
        }
        yyjson_arr_iter each = yyjson_arr_iter_with(v);
        for (auto* one = yyjson_arr_iter_next(&each); one != nullptr;
             one = yyjson_arr_iter_next(&each)) {
            if (!yyjson_is_null(one)) { // which ends no list
                walk(one, depth + 1);
            }
        }
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&it)) != nullptr;) {
            const auto conditions = around_.conditions.size();
            const auto ranks = around_.rank.size();
            const auto unknown = around_.unknown;
            const auto rank = std::ranges::find(kConditions, str(key)) - kConditions.begin();
            if (rank == std::ssize(kConditions)) {
                if (std::ranges::find(around_.conditions, str(key)) == around_.conditions.end()) {
                    around_.conditions.emplace_back(str(key));
                }
            } else if (rank != kDefault) {
                around_.unknown |= static_cast<std::uint8_t>(1U << static_cast<unsigned>(rank));
                around_.rank += static_cast<char>('0' + rank);
            }
            walk(yyjson_obj_iter_get_val(key), depth + 1);
            around_.conditions.resize(conditions);
            around_.rank.resize(ranks);
            around_.unknown = unknown;
        }
    }

    /// Where there are too many, those under the most conditions of the project's own go, the last
    /// of them first: what puts a target out is under no more than it, and so is kept with it.
    void keep(std::string_view path) {
        const auto most =
            std::ranges::max_element(kept_.rbegin(), kept_.rend(), {},
                                     [](const PackageTarget& t) { return t.conditions.size(); });
        const bool full = kept_.size() == kMaxTargets;
        if ((full && around_.conditions.size() >= most->conditions.size()) ||
            std::ranges::any_of(kept_, [&](const PackageTarget& before) {
                return (before.unknown & ~around_.unknown) == 0 &&
                       within(before.conditions, around_.conditions);
            })) {
            return;
        }
        if (full) {
            kept_.erase(std::prev(most.base()));
        }
        kept_.push_back(around_);
        kept_.back().path = path;
        kept_.back().rank += static_cast<char>('0' + kDefault);
    }

    PackageTarget around_; // the conditions around what is read, and no path
    std::vector<PackageTarget> kept_;
};

} // namespace

std::vector<PackageTarget> package_targets(yyjson_val* v) {
    return Reader().read(v);
}

std::vector<Choice> choices(const PackageName& name, const TsConfig& project) {
    struct Ranked {
        Choice choice;
        bool behind; // another one, which is always taken before it
    };

    std::vector<Ranked> all;
    all.reserve(name.targets.size());
    for (const auto& target : name.targets) {
        const auto unmet = std::ranges::count_if(target.conditions, [&](const std::string& c) {
            return std::ranges::find(project.conditions, c) == project.conditions.end();
        });
        const bool behind = unmet == 0 && std::ranges::any_of(all, [&](const Ranked& before) {
                                return before.choice.unmet == 0 &&
                                       (before.choice.target->unknown & ~target.unknown) == 0;
                            });
        all.push_back({.choice = {.target = &target, .unmet = unmet}, .behind = behind});
    }
    std::ranges::stable_sort(all, {}, [](const Ranked& r) {
        return std::tuple<std::ptrdiff_t, bool, bool, std::string_view>(
            r.choice.unmet, r.behind, r.choice.target->conditions.empty(), r.choice.target->rank);
    });
    std::vector<Choice> out;
    out.reserve(all.size());
    std::ranges::transform(all, std::back_inserter(out), &Ranked::choice);
    return out;
}

} // namespace ulsp::analysis::resolve
