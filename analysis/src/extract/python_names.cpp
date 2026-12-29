#include "analysis/extract/python_names.hpp"

#include <algorithm>
#include <array>
#include <map>

namespace ulsp::analysis::extract {
namespace {

/// Goes through the names that the imports at the top of a module bind, `*` too.
template <class Bound>
void bound_at_top(const FileFacts& facts, Bound&& bound) {
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            if (im.bound_visible[k].empty()) { // else a function's own
                bound(facts.str(im.bound_names[k]), i);
            }
        }
    }
}

} // namespace

std::uint32_t bound_for_good(const FileFacts& facts, std::span<const std::uint32_t> defs,
                             std::span<const std::uint32_t> imports) {
    std::uint32_t last = 0;
    for (const auto d : defs) {
        if (facts.defs.parent[d] == kNone && facts.defs.range[d].start_col == 0) {
            last = std::max(last, facts.defs.range[d].bytes.end);
        }
    }
    for (const auto i : imports) {
        if (runs_for_good(facts, i)) {
            last = std::max(last, facts.imports.range[i].bytes.end);
        }
    }
    return last;
}

std::vector<std::uint32_t> stars_over(const FileFacts& facts, std::string_view name) {
    std::vector<std::uint32_t> stars;
    std::vector<std::uint32_t> imports;
    if (facts.language != "python" || name.starts_with('_')) {
        return stars;
    }
    bound_at_top(facts, [&](std::string_view bound, std::uint32_t i) {
        if (bound == "*") {
            stars.push_back(i);
        } else if (bound == name) {
            imports.push_back(i);
        }
    });
    if (stars.empty()) {
        return stars;
    }
    std::vector<std::uint32_t> defs;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == name) {
            defs.push_back(d);
        }
    }
    std::erase_if(stars, [&, last = bound_for_good(facts, defs, imports)](std::uint32_t i) {
        return facts.imports.range[i].bytes.begin < last;
    });
    return stars;
}

std::vector<std::pair<std::string_view, std::uint32_t>> names_under_stars(const FileFacts& facts) {
    std::vector<std::pair<std::string_view, std::uint32_t>> out;
    if (facts.language != "python") {
        return out;
    }
    std::vector<std::uint32_t> stars;
    std::map<std::string_view, std::uint32_t> ends; // of the last that binds it for good
    const auto bind = [&](std::string_view name, std::uint32_t end) {
        auto& last = ends[name];
        last = std::max(last, end);
    };
    bound_at_top(facts, [&](std::string_view bound, std::uint32_t i) {
        if (bound == "*") {
            stars.push_back(facts.imports.range[i].bytes.begin);
        } else {
            bind(bound, bound_for_good(facts, {}, std::array{i}));
        }
    });
    if (stars.empty()) {
        return out;
    }
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == kNone) {
            bind(facts.str(facts.defs.name[d]), bound_for_good(facts, std::array{d}, {}));
        }
    }
    for (const auto& [name, end] : ends) {
        const auto over = stars.end() - std::ranges::lower_bound(stars, end);
        if (over != 0 && !name.starts_with('_')) {
            out.emplace_back(name, static_cast<std::uint32_t>(over));
        }
    }
    return out;
}

} // namespace ulsp::analysis::extract
