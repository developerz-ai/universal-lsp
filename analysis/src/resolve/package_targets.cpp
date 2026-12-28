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
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// Conditions nested deeper name no target: Node's own nest two or three, and a
/// file that nests a hundred thousand must not recurse the stack away.
constexpr int kMaxConditions = 16;

/// Each target of a name is looked for in each import of it.
constexpr std::size_t kMaxTargets = 32;

/// Each value of a document is held against each `null` in front of it. No package has as many.
constexpr std::size_t kMaxNulls = 128;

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
template <typename Condition>
bool within(const std::vector<Condition>& some, const std::vector<Condition>& all) {
    return some.size() <= all.size() && std::ranges::all_of(some, [&](const Condition& each) {
               return std::ranges::find(all, each) != all.end();
           });
}

/// Whether `one` is met wherever these conditions are.
bool met_where(const auto& one, const auto& conditions, std::uint8_t unknown) {
    return (one.unknown & ~unknown) == 0 && within(one.conditions, conditions);
}

/// Whether a `null` before `target` ends the search where these conditions are met and no others.
bool barred_where(const PackageTarget& target, const std::vector<std::string>& conditions,
                  std::uint8_t unknown) {
    return std::ranges::any_of(target.unless, [&](const PackageTarget::Null& null) {
        return met_where(null, conditions, unknown);
    });
}

/// The conditions around a value. Those of the project's own by a number each: a document may
/// repeat one of a megabyte, which is then neither copied nor compared again.
struct Around {
    std::vector<std::uint32_t> conditions;
    std::uint8_t unknown = 0;
};

/// The conditions around each `null` that may end the search, none twice.
class Nulls {
public:
    bool met_where(const Around& here) const {
        return std::ranges::any_of(all_, [&](const Around& null) {
            return resolve::met_where(null, here.conditions, here.unknown);
        });
    }

    /// One too many counts as one that is always met: rather is a file not found than a wrong one.
    void add(Around null) {
        if (all_.size() >= kMaxNulls) {
            null.conditions.clear();
        }
        if (!met_where(null)) {
            all_.push_back(std::move(null));
        }
    }

    Around take_last() {
        Around last = std::move(all_.back());
        all_.pop_back();
        return last;
    }

    std::size_t size() const { return all_.size(); }

    const std::vector<Around>& all() const { return all_; }

private:
    std::vector<Around> all_;
};

class Reader {
public:
    std::vector<PackageTarget> read(yyjson_val* v) && {
        walk(v, 0);
        std::vector<PackageTarget> out;
        out.reserve(kept_.size());
        for (const auto& kept : kept_) {
            auto& target = out.emplace_back();
            target.path = kept.path;
            target.conditions = named(kept.around.conditions);
            target.unknown = kept.around.unknown;
            target.rank = kept.rank;
            for (const auto& null : kept.unless) {
                target.unless.push_back(
                    {.conditions = named(null.conditions), .unknown = null.unknown});
            }
        }
        return out;
    }

private:
    struct Kept {
        std::string_view path;
        Around around;
        std::string rank;
        std::vector<Around> unless;
        /// Whether a `null` takes it away that takes nothing away of what is read now: a project
        /// may meet that one's conditions, and comes to what is behind the target then.
        bool passed = false;
    };

    void walk(yyjson_val* v, int depth) {
        if (const auto path = str(v); !path.empty()) {
            keep(path);
        } else if (!yyjson_is_obj(v) && yyjson_arr_size(v) == 0) { // an empty list is one as well
            end(around_);
        } else if (depth < kMaxConditions) {
            yyjson_is_arr(v) ? walk_list(v, depth) : walk_conditions(v, depth);
        }
    }

    /// The first entry that leads to a file. One that comes to `null` ends itself alone: Node goes
    /// on behind it, and takes that for the list's own answer where no entry has another.
    void walk_list(yyjson_val* v, int depth) {
        Nulls of_entries;
        yyjson_arr_iter each = yyjson_arr_iter_with(v);
        for (auto* one = yyjson_arr_iter_next(&each); one != nullptr;
             one = yyjson_arr_iter_next(&each)) {
            const auto before = nulls_.size();
            walk(one, depth + 1);
            if (nulls_.size() == before) {
                continue;
            }
            for (auto& kept : kept_) {
                kept.passed = kept.passed || kept.unless.size() > before;
            }
            while (nulls_.size() > before) {
                of_entries.add(nulls_.take_last());
            }
        }
        std::ranges::for_each(of_entries.all(), [&](const Around& null) { end(null); });
    }

    void walk_conditions(yyjson_val* v, int depth) {
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&it)) != nullptr;) {
            const auto conditions = around_.conditions.size();
            const auto ranks = rank_.size();
            const auto unknown = around_.unknown;
            const auto rank = std::ranges::find(kConditions, str(key)) - kConditions.begin();
            if (rank == std::ssize(kConditions)) {
                const auto own = number_of(str(key));
                if (std::ranges::find(around_.conditions, own) == around_.conditions.end()) {
                    around_.conditions.push_back(own);
                }
            } else if (rank != kDefault) {
                around_.unknown |= static_cast<std::uint8_t>(1U << static_cast<unsigned>(rank));
                rank_ += static_cast<char>('0' + rank);
            }
            walk(yyjson_obj_iter_get_val(key), depth + 1);
            around_.conditions.resize(conditions);
            rank_.resize(ranks);
            around_.unknown = unknown;
        }
    }

    /// Whether the search has ended, with a target or a `null`, wherever `here` is met.
    bool ended(const Around& here) const {
        return nulls_.met_where(here) || std::ranges::any_of(kept_, [&](const Kept& kept) {
                   return !kept.passed && met_where(kept.around, here.conditions, here.unknown);
               });
    }

    void end(const Around& here) {
        if (!ended(here)) {
            nulls_.add(here);
        }
    }

    /// Where there are too many, those under the most conditions of the project's own go, the last
    /// of them first: what puts a target out is under no more than it, and so is kept with it.
    void keep(std::string_view path) {
        const auto most =
            std::ranges::max_element(kept_.rbegin(), kept_.rend(), {}, [](const Kept& kept) {
                return kept.around.conditions.size();
            });
        const bool full = kept_.size() == kMaxTargets;
        if ((full && around_.conditions.size() >= most->around.conditions.size()) ||
            ended(around_)) {
            return;
        }
        if (full) {
            kept_.erase(std::prev(most.base()));
        }
        kept_.push_back({.path = path,
                         .around = around_,
                         .rank = rank_ + static_cast<char>('0' + kDefault),
                         .unless = nulls_.all()});
    }

    std::uint32_t number_of(std::string_view name) {
        const auto [at, is_new] =
            numbers_.try_emplace(name, static_cast<std::uint32_t>(names_.size()));
        if (is_new) {
            names_.push_back(name);
        }
        return at->second;
    }

    std::vector<std::string> named(const std::vector<std::uint32_t>& conditions) const {
        std::vector<std::string> out;
        out.reserve(conditions.size());
        for (const auto each : conditions) {
            out.emplace_back(names_[each]);
        }
        return out;
    }

    Around around_; // what is read
    std::string rank_;
    std::vector<Kept> kept_;
    Nulls nulls_; // those before what is read, without the ones of other entries of a list around
    std::unordered_map<std::string_view, std::uint32_t> numbers_; // names in the document
    std::vector<std::string_view> names_;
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
