#include "package_targets.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {
namespace {

/// Conditions nested deeper name no target: Node's own nest two or three, and a
/// file that nests a hundred thousand must not recurse the stack away.
constexpr int kMaxConditions = 16;

/// Each target of a name is looked for in each import of it.
constexpr std::size_t kMaxTargets = 32;

/// The conditions that Node and TypeScript know by themselves. Which of them an import meets is not
/// known here, so they are tried in the order in which a tree of sources is most likely to have
/// their file, not in the file's.
constexpr std::array kConditions{std::string_view{"source"},  std::string_view{"import"},
                                 std::string_view{"default"}, std::string_view{"require"},
                                 std::string_view{"types"},   std::string_view{"node"}};

std::string_view str(yyjson_val* v) {
    return yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v))
                            : std::string_view{};
}

/// Whether each import that comes to `v` ends there: Node goes on where nothing in it is met.
bool ends(yyjson_val* v) {
    while (yyjson_is_obj(v)) {
        v = yyjson_obj_get(v, "default");
    }
    return v != nullptr;
}

struct Branch {
    std::string_view condition;
    yyjson_val* value;
    std::ptrdiff_t rank; // in kConditions, or their number: one of the project's own
};

constexpr auto kOwn = std::ssize(kConditions);

/// The branches of `v` that an import can come to, in the order of the file; but those of
/// kConditions change places among themselves, into their order.
std::vector<Branch> branches(yyjson_val* v) {
    std::vector<Branch> out;
    yyjson_obj_iter it = yyjson_obj_iter_with(v);
    for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&it)) != nullptr;) {
        const auto rank = std::ranges::find(kConditions, str(key)) - kConditions.begin();
        out.push_back({.condition = str(key), .value = yyjson_obj_iter_get_val(key), .rank = rank});
        if (str(key) == "default" && ends(out.back().value)) {
            break; // none that is written after it is ever reached
        }
    }
    std::vector<Branch> known;
    std::ranges::copy_if(out, std::back_inserter(known),
                         [](const Branch& b) { return b.rank != kOwn; });
    std::ranges::stable_sort(known, {}, &Branch::rank);
    auto next = known.begin();
    for (auto& branch : out) {
        if (branch.rank != kOwn) {
            branch = *next++;
        }
    }
    return out;
}

/// Adds every target in `v`; `own` are the conditions around it that are not in kConditions.
void add_targets(yyjson_val* v, std::vector<std::string_view>& own, int depth,
                 std::vector<PackageTarget>& out) {
    if (out.size() == kMaxTargets && !own.empty()) {
        return;
    }
    if (const auto path = str(v); !path.empty()) {
        // One under no condition of its own goes before the others, so the cap takes it last.
        const auto conditional = [](const PackageTarget& t) { return !t.conditions.empty(); };
        const auto at = own.empty() ? std::ranges::find_if(out, conditional) : out.end();
        out.insert(at,
                   PackageTarget{.path = std::string(path),
                                 .conditions = std::vector<std::string>(own.begin(), own.end())});
        if (out.size() > kMaxTargets) {
            out.pop_back();
        }
        return;
    }
    if (!yyjson_is_obj(v) || depth == kMaxConditions) {
        return;
    }
    for (const auto& branch : branches(v)) {
        if (branch.rank == kOwn) {
            own.push_back(branch.condition);
        }
        add_targets(branch.value, own, depth + 1, out);
        if (branch.rank == kOwn) {
            own.pop_back();
        }
    }
}

} // namespace

std::vector<PackageTarget> package_targets(yyjson_val* v) {
    std::vector<PackageTarget> out;
    std::vector<std::string_view> own;
    add_targets(v, own, 0, out);
    return out;
}

} // namespace ulsp::analysis::resolve
