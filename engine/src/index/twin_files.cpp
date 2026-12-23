#include "engine/index/twin_files.hpp"

#include <algorithm>
#include <iterator>
#include <string_view>

namespace ulsp::indexer {
namespace {

std::string_view base_name(std::string_view path) {
    return path.substr(path.rfind('/') + 1);
}

/// The qualified names a file defines, sorted, each once.
std::vector<std::string_view> defined_in(const IndexSnapshot& snap, std::uint32_t file) {
    std::vector<std::string_view> out;
    for (const auto row : snap.rows_of_file(file)) {
        out.push_back(snap.symbols().qualified_name(row));
    }
    std::ranges::sort(out);
    out.erase(std::ranges::unique(out).begin(), out.end());
    return out;
}

bool nearly_the_same(const IndexSnapshot& snap, std::uint32_t a, std::uint32_t b) {
    constexpr std::size_t fewest = 4; // two files with one `main` each are no copies
    if (base_name(snap.files()[a]->path) != base_name(snap.files()[b]->path)) {
        return false;
    }
    const auto left = defined_in(snap, a);
    const auto right = defined_in(snap, b);
    std::vector<std::string_view> both;
    std::ranges::set_intersection(left, right, std::back_inserter(both));
    // Three of four, of all that either has.
    return both.size() >= fewest &&
           4 * both.size() >= 3 * (left.size() + right.size() - both.size());
}

} // namespace

bool TwinFiles::leaves_out(std::uint32_t file) {
    if (std::ranges::find(kept_, file) != kept_.end()) {
        return false;
    }
    if (std::ranges::find(left_out_, file, &TwinFile::file) != left_out_.end()) {
        return true;
    }
    for (const auto other : kept_) {
        if (nearly_the_same(snap_, file, other)) {
            left_out_.push_back({file, other});
            return true;
        }
    }
    kept_.push_back(file);
    return false;
}

} // namespace ulsp::indexer
