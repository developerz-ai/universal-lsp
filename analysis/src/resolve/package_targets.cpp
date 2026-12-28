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

/// Whether `one` is met wherever these conditions are.
bool met_where(const auto& one, const std::vector<std::string>& conditions, std::uint8_t unknown) {
    return (one.unknown & ~unknown) == 0 && within(one.conditions, conditions);
}

/// Whether a `null` before `target` ends the search where these conditions are met and no others.
bool barred_where(const PackageTarget& target, const std::vector<std::string>& conditions,
                  std::uint8_t unknown) {
    return std::ranges::any_of(target.unless, [&](const PackageTarget::Null& null) {
        return met_where(null, conditions, unknown);
    });
}

class Reader {
public:
    std::vector<PackageTarget> read(yyjson_val* v) && {
        walk(v, 0);
        std::vector<PackageTarget> out;
        out.reserve(kept_.size());
        std::ranges::transform(kept_, std::back_inserter(out),
                               [](Kept& kept) { return std::move(kept.target); });
        return out;
    }

private:
    struct Kept {
        PackageTarget target;
        /// Whether a `null` takes it away that takes nothing away of what is read now: a project
        /// may meet that one's conditions, and comes to what is behind the target then.
        bool passed = false;
    };

    void walk(yyjson_val* v, int depth) {
        if (const auto path = str(v); !path.empty()) {
            keep(path);
        } else if (!yyjson_is_obj(v) && yyjson_arr_size(v) == 0) { // an empty list is one as well
            end({.conditions = around_.conditions, .unknown = around_.unknown});
        } else if (depth < kMaxConditions) {
            yyjson_is_arr(v) ? walk_list(v, depth) : walk_conditions(v, depth);
        }
    }

    /// The first entry that leads to a file. One that comes to `null` ends itself alone: Node goes
    /// on behind it, and takes that for the list's own answer where no entry has another.
    void walk_list(yyjson_val* v, int depth) {
        std::vector<PackageTarget::Null> ended;
        yyjson_arr_iter each = yyjson_arr_iter_with(v);
        for (auto* one = yyjson_arr_iter_next(&each); one != nullptr;
             one = yyjson_arr_iter_next(&each)) {
            const auto before = nulls_.size();
            walk(one, depth + 1);
            for (auto& kept : kept_) {
                kept.passed = kept.passed || kept.target.unless.size() > before;
            }
            for (; nulls_.size() > before; nulls_.pop_back()) {
                if (ended.size() < kMaxTargets) {
                    ended.push_back(std::move(nulls_.back()));
                }
            }
        }
        std::ranges::for_each(ended, [&](PackageTarget::Null& null) { end(std::move(null)); });
    }

    void walk_conditions(yyjson_val* v, int depth) {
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

    /// Whether the search has ended, with a target or a `null`, wherever these conditions are met.
    bool ended(const std::vector<std::string>& conditions, std::uint8_t unknown) const {
        return std::ranges::any_of(kept_,
                                   [&](const Kept& kept) {
                                       return !kept.passed &&
                                              met_where(kept.target, conditions, unknown);
                                   }) ||
               std::ranges::any_of(nulls_, [&](const PackageTarget::Null& null) {
                   return met_where(null, conditions, unknown);
               });
    }

    void end(PackageTarget::Null null) {
        if (nulls_.size() < kMaxTargets && !ended(null.conditions, null.unknown)) {
            nulls_.push_back(std::move(null));
        }
    }

    /// Where there are too many, those under the most conditions of the project's own go, the last
    /// of them first: what puts a target out is under no more than it, and so is kept with it.
    void keep(std::string_view path) {
        const auto most =
            std::ranges::max_element(kept_.rbegin(), kept_.rend(), {}, [](const Kept& kept) {
                return kept.target.conditions.size();
            });
        const bool full = kept_.size() == kMaxTargets;
        if ((full && around_.conditions.size() >= most->target.conditions.size()) ||
            ended(around_.conditions, around_.unknown)) {
            return;
        }
        if (full) {
            kept_.erase(std::prev(most.base()));
        }
        auto& target = kept_.emplace_back(around_).target;
        target.path = path;
        target.rank += static_cast<char>('0' + kDefault);
        target.unless = nulls_;
    }

    PackageTarget around_; // the conditions around what is read, and no path
    std::vector<Kept> kept_;
    /// Those before what is read, without the ones of other entries of a list around it.
    std::vector<PackageTarget::Null> nulls_;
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
        const bool behind =
            unmet == 0 && (barred_where(target, project.conditions, target.unknown) ||
                           std::ranges::any_of(all, [&](const Ranked& before) {
                               const auto& other = *before.choice.target;
                               return met_where(other, project.conditions, target.unknown) &&
                                      !barred_where(other, project.conditions, target.unknown);
                           }));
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
