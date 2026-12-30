#include "analysis/extract/python_names.hpp"

#include "analysis/extract/python_arms.hpp"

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

/// `limit: int`, with no value.
bool only_typed(const FileFacts& facts, std::uint32_t def) {
    const auto at = facts.defs.name_range[def].bytes.begin;
    const auto& said = facts.literals;
    const auto begin = [](const Range& each) { return each.bytes.begin; };
    const auto here = std::ranges::lower_bound(said.range, at, {}, begin);
    return here != said.range.end() && here->bytes.begin == at &&
           facts.str(said.label[static_cast<std::size_t>(here - said.range.begin())]) == kOnlyTyped;
}

} // namespace

bool says_of_a_module(std::string_view label) noexcept {
    return label == kListedName || gives_a_value(label) || label == kOnlyTyped ||
           label == kPostponed || is_arm(label);
}

bool gives_a_value(std::string_view label) noexcept {
    return label == kGivenValue || label == kGivenLater;
}

bool keeps_its_values(DefKind kind) noexcept {
    return kind == DefKind::variable || kind == DefKind::constant;
}

TopBinding bound_by_definition(const FileFacts& facts, std::uint32_t def) {
    const auto& range = facts.defs.range[def];
    if (!keeps_its_values(facts.defs.kind[def])) {
        return {.by = By::definition,
                .row = def,
                .end = range.bytes.end,
                .sure = range.start_col == 0,
                .begin = range.bytes.begin,
                .column = range.start_col};
    }
    const bool given = !only_typed(facts, def);
    return {.by = By::variable,
            .row = def,
            .end = given ? range.bytes.end : 0,
            .sure = given && range.start_col == 0,
            .begin = range.bytes.begin,
            .column = range.start_col};
}

TopBinding bound_by_value(const FileFacts& facts, std::uint32_t value, std::uint32_t def) {
    const bool later = facts.str(facts.literals.label[value]) == kGivenLater;
    const auto& range = facts.literals.range[value];
    return {.by = def == kNone ? By::value : By::variable,
            .row = def,
            .end = later ? kNone : range.bytes.end,
            .begin = range.bytes.begin};
}

TopBinding bound_by_import(const FileFacts& facts, std::uint32_t row, std::uint32_t name) {
    const auto& im = facts.imports;
    const auto bound = facts.str(im.bound_names[name]);
    return {.by = bound == "*"                                ? By::star
                  : bound.find('.') != std::string_view::npos ? By::package
                                                              : By::import,
            .row = row,
            .name = name,
            // `global run` in the function around it: seen in the whole file.
            .end = runs_with_module(facts, row) ? im.range[row].bytes.end : kNone,
            .sure = runs_with_module(facts, row) && im.range[row].start_col == 0,
            .begin = im.range[row].bytes.begin,
            .column = im.range[row].start_col};
}

bool bound_at_top(const FileFacts& facts, std::uint32_t name) {
    return facts.imports.bound_visible[name].empty();
}

std::string_view bound_name(const FileFacts& facts, std::uint32_t name) {
    const auto whole = facts.str(facts.imports.bound_names[name]);
    return whole.substr(0, whole.find('.'));
}

bool runs_with_module(const FileFacts& facts, std::uint32_t row) {
    return facts.imports.visible[row].empty();
}

void in_order(std::vector<TopBinding>& bindings) {
    std::ranges::sort(bindings, {}, order);
}

bool of_one_sort(const std::vector<TopBinding>& all) {
    return std::ranges::all_of(all, [&](const TopBinding& b) {
        return b.by == all.front().by && (b.by == By::definition || b.by == By::variable);
    });
}

bool plainly_listed(const std::vector<TopBinding>& all) {
    const auto by_star = [](const TopBinding& b) { return b.by == By::star; };
    const auto own = std::ranges::find_if_not(all, by_star); // which gives no `__all__`
    return own != all.end() && own->by == By::variable && own->sure &&
           std::all_of(std::next(own), all.end(), by_star);
}

TopNames::TopNames(const FileFacts& facts) {
    const auto& im = facts.imports;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == kNone) {
            named_.push_back({facts.str(facts.defs.name[d]), bound_by_definition(facts, d)});
        }
    }
    const auto by_name = [](const Named& n) { return std::pair(n.name, order(n.by)); };
    std::ranges::sort(named_, {}, by_name);
    std::vector<Named> values;
    std::vector<std::string_view> listed;
    for (std::uint32_t k = 0; k < facts.literals.size(); ++k) {
        const auto label = facts.str(facts.literals.label[k]);
        const auto name = facts.str(facts.literals.value[k]);
        if (gives_a_value(label)) {
            auto own = kNone; // the first in the file
            for (const auto& each : std::ranges::equal_range(named_, name, {}, &Named::name)) {
                own = each.by.by == By::variable ? std::min(own, each.by.row) : own;
            }
            values.push_back({name, bound_by_value(facts, k, own)});
        } else if (label == kListedName) {
            listed.push_back(name);
        }
    }
    std::ranges::move(values, std::back_inserter(named_));
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        for (auto k = im.first_bound[i]; k < im.first_bound[i] + im.bound_count[i]; ++k) {
            const auto by = bound_by_import(facts, i, k);
            if (by.by == By::star) {
                stars_.push_back(by);
            } else if (bound_at_top(facts, k)) {
                named_.push_back({bound_name(facts, k), by});
            }
        }
    }
    std::ranges::sort(named_, {}, by_name);
    in_order(stars_);
    const auto all = of("__all__");
    has_list_ = all.size() > stars_.size();
    if (plainly_listed(all)) {
        std::ranges::sort(listed);
        listed_ = std::move(listed);
    }
}

std::vector<TopBinding> TopNames::of(std::string_view name) const {
    auto out = stars_;
    for (const auto& each : std::ranges::equal_range(named_, name, {}, &Named::name)) {
        out.push_back(each.by);
    }
    in_order(out);
    return out;
}

Listed TopNames::lists(std::string_view name) const {
    if (!listed_) {
        return has_list_ ? Listed::untold : Listed::nothing;
    }
    return std::ranges::binary_search(*listed_, name) ? Listed::yes : Listed::no;
}

std::span<const std::string_view> TopNames::listed() const {
    return listed_ ? std::span<const std::string_view>(*listed_)
                   : std::span<const std::string_view>{};
}

bool bound_by_others_too(const FileFacts& facts, std::string_view name) {
    if (facts.language != "python") {
        return false;
    }
    // Asked of one name of a file, which is gone through for it as it is.
    std::size_t definitions = 0;
    std::size_t variables = 0;
    std::size_t others = 0;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.defs.parent[d] == kNone && facts.str(facts.defs.name[d]) == name) {
            ++(keeps_its_values(facts.defs.kind[d]) ? variables : definitions);
        }
    }
    for (std::uint32_t k = 0; variables == 0 && k < facts.literals.size(); ++k) {
        others += gives_a_value(facts.str(facts.literals.label[k])) &&
                          facts.str(facts.literals.value[k]) == name
                      ? 1U
                      : 0U;
    }
    for (std::uint32_t k = 0; k < facts.imports.bound_names.size(); ++k) {
        const auto bound = bound_name(facts, k);
        others += bound == "*" || (bound == name && bound_at_top(facts, k)) ? 1U : 0U;
    }
    return (others != 0 && definitions + variables + others > 1) ||
           (definitions != 0 && variables != 0);
}

Annotation annotation(const FileFacts& facts, std::uint32_t ref, std::string_view path) {
    const auto& refs = facts.refs;
    const bool named =
        refs.context[ref] == RefContext::type || refs.context[ref] == RefContext::read;
    if (!named || (refs.mixin[ref] & (kReadThere | kReadLate)) == 0) {
        return Annotation::none;
    }
    const bool late = (refs.mixin[ref] & kReadLate) != 0 || path.ends_with(".pyi");
    return late ? Annotation::late : Annotation::either;
}

bool postponed(const FileFacts& facts) {
    return std::ranges::any_of(facts.literals.label,
                               [&](StrRef label) { return facts.str(label) == kPostponed; });
}

std::vector<std::uint32_t> read_between(const FileFacts& facts, std::string_view name,
                                        const std::vector<TopBinding>& all) {
    std::vector<std::uint32_t> out;
    constexpr std::size_t most = 64; // looked at: behind a longer table there may be one
    const auto& defs = facts.defs;   // in the order of the text
    const auto begin = [](const Range& each) { return each.bytes.begin; };
    for (std::size_t i = 0; i + 1 < all.size(); ++i) {
        const auto from = all[i].end;
        if (from == 0 || from == kNone || from == all[i + 1].end) {
            continue; // binds nothing, or at any time
        }
        auto d = static_cast<std::size_t>(std::ranges::lower_bound(defs.range, from, {}, begin) -
                                          defs.range.begin());
        const auto stop = std::min(d + most, defs.size());
        while (d < stop && begin(defs.range[d]) < all[i + 1].end &&
               (defs.parent[d] != kNone || keeps_its_values(defs.kind[d]) ||
                facts.str(defs.name[d]) == name)) {
            ++d;
        }
        if (d < defs.size() && begin(defs.range[d]) < all[i + 1].end) {
            out.push_back(from);
        }
    }
    return out;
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

std::vector<std::pair<std::string_view, std::string>> names_bound_again(const FileFacts& facts,
                                                                        const TopNames& names) {
    const auto& all = names.all();
    const auto& stars = names.stars();
    const auto stars_above = [&](std::uint32_t end) {
        return std::ranges::lower_bound(stars, end, {}, &TopBinding::end) - stars.begin();
    };
    std::vector<std::pair<std::string_view, std::string>> out;
    for (auto at = all.begin(); at != all.end();) {
        const auto end = std::find_if(at, all.end(),
                                      [&](const TopNames::Named& n) { return n.name != at->name; });
        const bool alone = std::next(at) == end;
        const bool defined = std::all_of(at, end, [&](const TopNames::Named& n) {
            return n.by.by == at->by.by && (n.by.by == By::definition || n.by.by == By::variable);
        });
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
            how += last->by.by == By::definition ? "def"
                   : last->by.by == By::variable ? "var"
                   : last->by.by == By::value    ? "="
                                                 : taken(facts, last->by);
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
