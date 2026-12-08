#include "engine/install/diff.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::install {
namespace {

constexpr std::size_t kContext = 3;

std::vector<std::string_view> split_lines(std::string_view text) {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        lines.push_back(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
    }
    return lines;
}

std::string range(std::size_t start, std::size_t count) {
    // Unified-diff convention: an empty range names the line before it.
    return std::to_string(count == 0 ? start : start + 1) + "," + std::to_string(count);
}

} // namespace

std::string unified_diff(std::string_view label, std::string_view before, std::string_view after) {
    if (before == after) {
        return {};
    }
    const std::vector<std::string_view> a = split_lines(before);
    const std::vector<std::string_view> b = split_lines(after);
    std::size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) {
        ++prefix;
    }
    std::size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix]) {
        ++suffix;
    }
    const std::size_t lead = std::min(prefix, kContext);
    const std::size_t trail = std::min(suffix, kContext);
    const std::size_t start = prefix - lead;
    const std::size_t a_count = a.size() - prefix - suffix + lead + trail;
    const std::size_t b_count = b.size() - prefix - suffix + lead + trail;

    std::string out = "--- " + std::string(label) + "\n+++ " + std::string(label) + "\n";
    out += "@@ -" + range(start, a_count) + " +" + range(start, b_count) + " @@\n";
    for (std::size_t i = start; i < prefix; ++i) {
        out += " " + std::string(a[i]) + "\n";
    }
    for (std::size_t i = prefix; i < a.size() - suffix; ++i) {
        out += "-" + std::string(a[i]) + "\n";
    }
    for (std::size_t i = prefix; i < b.size() - suffix; ++i) {
        out += "+" + std::string(b[i]) + "\n";
    }
    for (std::size_t i = a.size() - suffix; i < a.size() - suffix + trail; ++i) {
        out += " " + std::string(a[i]) + "\n";
    }
    return out;
}

} // namespace ulsp::install
