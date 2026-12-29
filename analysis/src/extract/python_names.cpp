#include "analysis/extract/python_names.hpp"

#include <algorithm>
#include <iterator>
#include <tuple>

namespace ulsp::analysis::extract {
namespace {

using By = TopBinding::By;

auto order(const TopBinding& b) {
    return std::tuple(b.end, b.by, b.row, b.name);
}

/// `.impl run` of `from .impl import run as go`.
std::string taken(const FileFacts& facts, const TopBinding& import) {
    return std::string(facts.str(facts.imports.spec[import.row])) + " " +
           std::string(facts.str(facts.imports.exported_names[import.name]));
}

/// Goes through the names that the imports of a module bind at its top, `*` too.
template <class Bound>
void imported_at_top(const FileFacts& facts, Bound&& bound) {
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            if (bound_at_top(facts, k)) {
                bound(facts.str(im.bound_names[k]), bound_by_import(facts, i, k));
            }
        }
    }
}

} // namespace

TopBinding bound_by_definition(const FileFacts& facts, std::uint32_t def) {
    const auto& range = facts.defs.range[def];
    return {.by = By::definition, .row = def, .end = range.bytes.end, .sure = range.start_col == 0};
}

TopBinding bound_by_import(const FileFacts& facts, std::uint32_t row, std::uint32_t name) {
    const auto& im = facts.imports;
    const bool at_any_time = !im.visible[row].empty(); // and seen in the whole file: `global run`
    return {.by = facts.str(im.bound_names[name]) == "*" ? By::star : By::import,
            .row = row,
            .name = name,
            .end = at_any_time ? kNone : im.range[row].bytes.end,
            .sure = im.range[row].start_col == 0};
}

bool bound_at_top(const FileFacts& facts, std::uint32_t name) {
    return facts.imports.bound_visible[name].empty();
}

std::vector<TopBinding> top_bindings(const FileFacts& facts, std::string_view name) {
    std::vector<TopBinding> out;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == kNone && facts.str(facts.defs.name[d]) == name) {
            out.push_back(bound_by_definition(facts, d));
        }
    }
    imported_at_top(facts, [&](std::string_view bound, const TopBinding& by) {
        if (bound == name || by.by == By::star) {
            out.push_back(by);
        }
    });
    in_order(out);
    return out;
}

void in_order(std::vector<TopBinding>& bindings) {
    std::ranges::sort(bindings, {}, order);
}

bool bound_by_others_too(const FileFacts& facts, std::string_view name) {
    const auto all =
        facts.language == "python" ? top_bindings(facts, name) : std::vector<TopBinding>{};
    return all.size() > 1 &&
           std::ranges::any_of(all, [](const TopBinding& b) { return b.by != By::definition; });
}

std::uint32_t runs_at(const FileFacts& facts, std::uint32_t at, std::uint32_t enclosing) {
    for (auto def = enclosing; def != kNone; def = facts.defs.parent[def]) {
        // A class's body runs where it stands, and so do the defaults of a function.
        if (callable(facts.defs.kind[def]) && at >= facts.defs.signature[def].end) {
            return kNone;
        }
    }
    return at;
}

std::vector<std::pair<std::string_view, std::string>> names_bound_again(const FileFacts& facts) {
    struct Named {
        std::string_view name;
        TopBinding by;
    };

    if (facts.language != "python") {
        return {};
    }
    std::vector<std::uint32_t> stars; // where each ends
    std::vector<Named> all;
    imported_at_top(facts, [&](std::string_view bound, const TopBinding& by) {
        if (by.by == By::star) {
            stars.push_back(by.end);
        } else {
            all.push_back({bound, by});
        }
    });
    if (all.empty() && stars.empty()) {
        return {};
    }
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == kNone) {
            all.push_back({facts.str(facts.defs.name[d]), bound_by_definition(facts, d)});
        }
    }
    std::ranges::sort(all, {}, [](const Named& n) { return std::pair(n.name, order(n.by)); });
    std::ranges::sort(stars);
    const auto stars_above = [&](std::uint32_t end) {
        return std::ranges::lower_bound(stars, end) - stars.begin();
    };
    std::vector<std::pair<std::string_view, std::string>> out;
    for (auto at = all.begin(); at != all.end();) {
        const auto end =
            std::find_if(at, all.end(), [&](const Named& n) { return n.name != at->name; });
        const bool alone = std::next(at) == end;
        const bool defined =
            std::all_of(at, end, [](const Named& n) { return n.by.by == By::definition; });
        auto last = std::prev(end); // that runs for sure, or the first of them
        while (last != at && !last->by.sure) {
            --last;
        }
        std::string how;
        auto passed = last->by.sure ? stars_above(last->by.end) : 0;
        const auto pass_stars = [&](std::uint32_t to) {
            const auto above = stars_above(to);
            how += above == passed ? "" : " *" + std::to_string(above - passed);
            passed = above;
        };
        for (; last != end; ++last) {
            pass_stars(last->by.end);
            how += last->by.sure ? " " : " ?";
            how += last->by.by == By::definition ? "def" : taken(facts, last->by);
        }
        pass_stars(kNone);
        // One statement alone says what it is, and definitions are told apart by themselves.
        if (how.find_first_of("*?") != std::string::npos || !(alone || defined)) {
            out.emplace_back(at->name, std::move(how));
        }
        at = end;
    }
    return out;
}

} // namespace ulsp::analysis::extract
