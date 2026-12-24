#include "engine/index/twin_files.hpp"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

namespace ulsp::indexer {
namespace {

std::string_view base_name(std::string_view path) {
    return path.substr(path.rfind('/') + 1);
}

/// Of the names two files define.
bool nearly_the_same(const std::vector<std::string_view>& left,
                     const std::vector<std::string_view>& right) {
    constexpr std::size_t fewest = 4; // two files with one `main` each are no copies
    std::vector<std::string_view> both;
    std::ranges::set_intersection(left, right, std::back_inserter(both));
    // Three of four, of all that either has.
    return both.size() >= fewest &&
           4 * both.size() >= 3 * (left.size() + right.size() - both.size());
}

} // namespace

const std::vector<std::string_view>& TwinFiles::names(Asked& asked) const {
    if (!asked.names) {
        auto& out = asked.names.emplace();
        for (const auto row : snap_.rows_of_file(asked.file)) {
            out.push_back(snap_.symbols().qualified_name(row));
        }
        std::ranges::sort(out);
        out.erase(std::ranges::unique(out).begin(), out.end());
    }
    return *asked.names;
}

bool TwinFiles::leaves_out(std::uint32_t file) {
    if (std::ranges::find(kept_, file, &Asked::file) != kept_.end()) {
        return false;
    }
    if (std::ranges::find(left_out_, file, &TwinFile::file) != left_out_.end()) {
        return true;
    }
    const auto called = [&](std::uint32_t f) { return base_name(snap_.files()[f]->path); };
    Asked asked{.file = file, .names = {}};
    for (auto& other : kept_) {
        if (called(file) == called(other.file) && nearly_the_same(names(asked), names(other))) {
            left_out_.push_back({file, other.file});
            return true;
        }
    }
    kept_.push_back(std::move(asked));
    return false;
}

} // namespace ulsp::indexer
