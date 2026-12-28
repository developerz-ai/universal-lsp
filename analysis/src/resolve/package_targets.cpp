#include "package_targets.hpp"

#include <yyjson.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>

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
    int run;

    bool own() const noexcept { return rank == std::ssize(kConditions); }
};

/// The branches of `v` that an import can come to, in the order of the file. Whether one of the
/// project's own or `default` is met is known, so those have a run each: what may change places are
/// the others between two of them.
std::vector<Branch> branches(yyjson_val* v) {
    std::vector<Branch> out;
    int run = 0;
    yyjson_obj_iter it = yyjson_obj_iter_with(v);
    for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&it)) != nullptr;) {
        Branch branch{.condition = str(key),
                      .value = yyjson_obj_iter_get_val(key),
                      .rank = std::ranges::find(kConditions, str(key)) - kConditions.begin(),
                      .run = run};
        const bool last = branch.condition == "default";
        if (last || branch.own()) {
            branch.run = ++run;
            ++run;
        }
        out.push_back(branch);
        if (last && ends(branch.value)) {
            break; // none that is written after it is ever reached
        }
    }
    return out;
}

/// Reads the targets of one name. Of two that an import may come to, the one goes first that Node
/// takes; where that depends on what of kConditions is met, the one more likely to be there.
class Reader {
public:
    std::vector<PackageTarget> read(yyjson_val* v) && {
        fallbacks(v, 0); // before the others, so the cap takes them last
        conditional(v, 0);
        return std::move(out_);
    }

private:
    /// The targets in `v` under no other condition of the project's own than `own_`.
    void fallbacks(yyjson_val* v, int depth) {
        if (const auto path = str(v); !path.empty() && out_.size() < kMaxTargets) {
            out_.push_back({.path = std::string(path), .conditions = {own_.begin(), own_.end()}});
        }
        if (depth == kMaxConditions) {
            return;
        }
        auto all = branches(v);
        std::erase_if(all, [](const Branch& b) { return b.own(); });
        std::ranges::stable_sort(all, {}, &Branch::rank);
        for (const auto& branch : all) {
            fallbacks(branch.value, depth + 1);
        }
    }

    /// Those under another one.
    void conditional(yyjson_val* v, int depth) {
        if (depth == kMaxConditions || out_.size() == kMaxTargets) {
            return;
        }
        auto all = branches(v);
        std::ranges::stable_sort(all, {}, [](const Branch& b) { return std::pair{b.run, b.rank}; });
        for (const auto& branch : all) {
            if (!branch.own()) {
                conditional(branch.value, depth + 1);
                continue;
            }
            own_.push_back(branch.condition);
            conditional(branch.value, depth + 1);
            fallbacks(branch.value, depth + 1);
            own_.pop_back();
        }
    }

    std::vector<std::string_view> own_; // the conditions around what is read that are the project's
    std::vector<PackageTarget> out_;
};

} // namespace

std::vector<PackageTarget> package_targets(yyjson_val* v) {
    return Reader().read(v);
}

} // namespace ulsp::analysis::resolve
