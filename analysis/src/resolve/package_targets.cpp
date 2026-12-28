// Node goes through the conditions of a name in the order of the file, into each that is met, and
// takes the first file that it comes to; `null` ends the search, in a list only that of its entry.
// Which of the project's own conditions are met a tsconfig says. Of `import`, `require` and the
// like nobody here knows it, so each set of them is followed at once, as one bit of a number.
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
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

/// Values nested deeper are not read: Node's own nest two or three, and a file that nests a
/// hundred thousand must not recurse the stack away.
constexpr int kMaxDepth = 16;

/// All values of a name are gone through for each import of it. Those behind that many are not
/// read. The first that is met is taken, so another file is never tried for that, only none.
constexpr std::size_t kMaxValues = 8192;

/// Each choice is looked for in each import of a name.
constexpr std::size_t kMaxChoices = 32;

/// The conditions that Node and TypeScript know by themselves, in the order in which a tree of
/// sources is most likely to have the file. `default` is always met.
constexpr std::array kConditions{std::string_view{"source"},  std::string_view{"import"},
                                 std::string_view{"default"}, std::string_view{"require"},
                                 std::string_view{"types"},   std::string_view{"node"}};
constexpr std::size_t kDefault = 2;
static_assert(kConditions.at(kDefault) == "default");

/// Sets of these conditions, a bit each: the one with the number 5 is of the first and the third.
using Sets = std::uint32_t;
static_assert(std::size_t{1} << (kConditions.size() - 1) == 32, "a bit for each set of them");
constexpr Sets kEverySet = ~Sets{0};

/// Those with the condition `rank` of kConditions in them.
constexpr Sets sets_with(std::size_t rank) {
    const auto bit = rank < kDefault ? rank : rank - 1; // `default` has none
    Sets out = 0;
    for (std::size_t set = 0; set < 32; ++set) {
        out |= ((set >> bit) & 1U) << set;
    }
    return out;
}

std::string_view str(yyjson_val* v) {
    return yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v))
                            : std::string_view{};
}

bool is_among(const auto& all, std::string_view one) {
    return std::ranges::find(all, one) != all.end();
}

class Reader {
public:
    std::vector<PackageValue> read(yyjson_val* v) && {
        read(v, {}, 0);
        return std::move(values_);
    }

private:
    void read(yyjson_val* v, std::string_view condition, int depth) {
        full_ = full_ || depth == kMaxDepth || values_.size() == kMaxValues;
        if (full_) {
            return;
        }
        const auto at = values_.size();
        const auto path = str(v);
        const auto kind = yyjson_is_obj(v)          ? PackageValue::Kind::conditions
                          : yyjson_arr_size(v) != 0 ? PackageValue::Kind::list
                          : path.empty()            ? PackageValue::Kind::null // or an empty list
                                                    : PackageValue::Kind::file;
        values_.push_back(
            {.kind = kind, .condition = std::string(condition), .path = std::string(path)});
        yyjson_obj_iter it = yyjson_obj_iter_with(v);
        for (yyjson_val* key = nullptr; !full_ && (key = yyjson_obj_iter_next(&it)) != nullptr;) {
            read(yyjson_obj_iter_get_val(key), str(key), depth + 1);
        }
        yyjson_arr_iter each = yyjson_arr_iter_with(v);
        for (yyjson_val* one = nullptr; !full_ && (one = yyjson_arr_iter_next(&each)) != nullptr;) {
            read(one, {}, depth + 1);
        }
        values_[at].end = values_.size();
    }

    std::vector<PackageValue> values_;
    bool full_ = false;
};

/// One search through the values of a name, for all sets at once.
class Search {
public:
    Search(const PackageName& name, const TsConfig& project)
        : values_(name.values), project_(project) {}

    std::vector<Choice> run() && {
        if (!values_.empty()) {
            go(0, {});
        }
        std::vector<Choice> out;
        out.reserve(best_.size());
        std::ranges::transform(best_, std::back_inserter(out), &Ranked::choice);
        return out;
    }

private:
    /// Where a value is reached, and under what.
    struct Way {
        Sets here = kEverySet; // the sets with which this project comes to it
        Sets any = kEverySet;  // those with which one does that names no more conditions than `own`
        std::ptrdiff_t unmet = 0; // of `own`, those that this project does not name
    };

    /// What came of a value: the sets with which the search found a file in it, or a `null`.
    struct Found {
        Sets file = 0;
        Sets null = 0;

        Sets ended() const { return file | null; }

        void add(const Found& other) {
            file |= other.file;
            null |= other.null;
        }
    };

    struct Result {
        Found here;
        Found any;
        Sets doubt = 0; // the sets with which a project that names more may come to a `null`
    };

    struct Ranked {
        Choice choice;
        bool behind; // never taken in this project: a file or a `null` before it always is
        bool own;
        std::string rank;

        auto key() const {
            return std::tuple<std::ptrdiff_t, bool, bool, std::string_view>(choice.unmet, behind,
                                                                            !own, rank);
        }
    };

    Result go(std::size_t at, const Way& way) {
        const auto& value = values_[at];
        switch (value.kind) {
        case PackageValue::Kind::file:
            offer(value, way);
            return {.here = {.file = way.here}, .any = {.file = way.any}};
        case PackageValue::Kind::null:
            return {.here = {.null = way.here}, .any = {.null = way.any}};
        case PackageValue::Kind::list:
            return through_list(at, way);
        case PackageValue::Kind::conditions:
            return through_conditions(at, way);
        }
        return {};
    }

    /// The first entry with a file. One that comes to `null` ends itself alone; it is the list's
    /// own answer where no entry has a file.
    Result through_list(std::size_t at, Way way) {
        Result all;
        for (auto i = at + 1; i < values_[at].end && (way.here | way.any) != 0;
             i = values_[i].end) {
            const auto one = go(i, way);
            all.here.add(one.here);
            all.any.add(one.any);
            all.doubt |= one.doubt;
            way.here &= ~one.here.file;
            way.any &= ~(one.any.file & ~one.doubt);
        }
        all.any.null &= ~all.any.file;
        all.doubt &= way.any;
        return all;
    }

    Result through_conditions(std::size_t at, Way way) {
        Result all;
        for (auto i = at + 1; i < values_[at].end && (way.here | way.any) != 0;
             i = values_[i].end) {
            const std::string_view condition = values_[i].condition;
            const auto rank = static_cast<std::size_t>(std::ranges::find(kConditions, condition) -
                                                       kConditions.begin());
            if (rank == kConditions.size() && !is_among(own_, condition)) {
                const auto one = under_own(i, way);
                all.here.add(one.here);
                all.doubt |= one.any.null | one.doubt;
                way.here &= ~one.here.ended();
                continue;
            }
            Way in = way;
            const auto ranks = rank_.size();
            if (rank < kConditions.size() && rank != kDefault) {
                in.here &= sets_with(rank);
                in.any &= sets_with(rank);
                rank_ += static_cast<char>('0' + rank);
            }
            const auto one = go(i, in);
            rank_.resize(ranks);
            all.here.add(one.here);
            all.any.add(one.any);
            all.doubt |= one.doubt;
            way.here &= ~one.here.ended();
            way.any &= ~one.any.ended();
        }
        return all;
    }

    /// The value at `i`, under a condition of the project's own.
    Result under_own(std::size_t i, Way way) {
        const std::string_view condition = values_[i].condition;
        if (!is_among(project_.conditions, condition)) {
            way.here = 0;
            ++way.unmet;
        }
        own_.push_back(condition);
        const auto out = go(i, way);
        own_.pop_back();
        return out;
    }

    /// Keeps the best: a name may have thousands.
    void offer(const PackageValue& file, const Way& way) {
        if ((way.here | way.any) == 0) {
            return; // no project takes it
        }
        Ranked ranked{.choice = {.file = &file, .unmet = way.unmet},
                      .behind = way.unmet == 0 && way.here == 0,
                      .own = !own_.empty(),
                      .rank = rank_ + static_cast<char>('0' + kDefault)};
        const auto at = std::ranges::upper_bound(best_, ranked.key(), {}, &Ranked::key);
        if (at == best_.end() && best_.size() == kMaxChoices) {
            return;
        }
        best_.insert(at, std::move(ranked));
        if (best_.size() > kMaxChoices) {
            best_.pop_back();
        }
    }

    const std::vector<PackageValue>& values_;
    const TsConfig& project_;
    std::vector<std::string_view> own_; // the project's own conditions around what is gone through
    std::string rank_;                  // and the others, by their place in kConditions
    std::vector<Ranked> best_;
};

} // namespace

std::vector<PackageValue> package_values(yyjson_val* v) {
    return Reader().read(v);
}

std::vector<Choice> choices(const PackageName& name, const TsConfig& project) {
    return Search(name, project).run();
}

} // namespace ulsp::analysis::resolve
