#include "index/elixir_aliases.hpp"

#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <array>
#include <ranges>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::DefKind;
using analysis::extract::kNone;

namespace {

constexpr std::string_view own_module = "__MODULE__";

bool is_module(DefKind kind) {
    return kind == DefKind::module || kind == DefKind::interface;
}

/// Whether `code`, what stands from a statement on, may go on in another part of the block: behind
/// the `else` of an `if`, or the parenthesis that the statement stands in. A word of a string says
/// so too: then both names stay possible.
bool leaves_its_part(std::string_view code) {
    constexpr std::array<std::string_view, 4> parts{"else", "rescue", "catch", "after"};
    int open = 0;
    for (const char c : code) {
        open += c == '(' ? 1 : c == ')' ? -1 : 0;
        if (open < 0) {
            return true;
        }
    }
    return std::ranges::any_of(parts, [&](std::string_view part) { return has_word(code, part); });
}

} // namespace

bool within_module(std::string_view whole, std::string_view module) {
    return whole.starts_with(module) &&
           (whole.size() == module.size() || whole[module.size()] == '.');
}

std::string_view without_root(std::string_view path) {
    constexpr std::string_view root = "Elixir.";
    return path.starts_with(root) ? path.substr(root.size()) : path;
}

ElixirAliases::ElixirAliases(const analysis::extract::FileFacts& facts, std::string_view text)
    : facts_(facts), text_(text) {
    std::vector<std::string_view> specs; // what each says, as it is written
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
            const auto at = imports.first_bound[i] + k;
            const auto statement = imports.range[i].bytes;
            const auto said = text.substr(std::min<std::size_t>(statement.begin, text.size()),
                                          statement.end - statement.begin);
            bound_.push_back({.name = facts.str(imports.bound_names[at]),
                              .seen = imports.bound_visible[at],
                              .whole = std::string(facts.str(imports.spec[i])),
                              .around = analysis::extract::definition_at(facts, statement.begin),
                              .statement = statement.begin,
                              .given = said.find("as:") != std::string_view::npos});
        }
    }
    const auto& defs = facts.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto around = defs.parent[d];
        if (!is_module(defs.kind[d]) || around == kNone || !is_module(defs.kind[around])) {
            continue;
        }
        const auto first = first_part(facts.str(defs.name[d]));
        auto whole = std::string(facts.str(defs.qualified_name[around]));
        whole.append(".").append(first);
        bound_.push_back({.name = first,
                          .seen = {defs.range[d].bytes.begin, defs.range[around].bytes.end},
                          .whole = std::move(whole),
                          .around = around});
    }
    std::ranges::stable_sort(bound_, {}, [](const Bound& each) { return each.seen.begin; });
    for (std::uint32_t i = 0; i < bound_.size(); ++i) {
        // `alias S.Till` below `alias Shop, as: S`: what it stands on is above it, and known.
        Bound& each = bound_[i];
        if (each.statement != kNone) {
            each.whole = whole(each.whole, each.statement, &each.sure);
        }
        by_name_[each.name].push_back(i);
    }
}

bool ElixirAliases::hides(const Bound& later, const Bound& earlier, std::uint32_t at) const {
    if (later.seen.end == earlier.seen.end && later.around == earlier.around) {
        return true; // of one block
    }
    const auto end = later.around == kNone ? kNone : facts_.defs.range[later.around].bytes.end;
    return at < end && at <= text_.size() && later.seen.begin < at &&
           !leaves_its_part(text_.substr(later.seen.begin, at - later.seen.begin));
}

std::vector<const ElixirAliases::Bound*> ElixirAliases::of(std::string_view name,
                                                           std::uint32_t at) const {
    std::vector<const Bound*> out;
    const auto named = by_name_.find(name);
    if (named == by_name_.end()) {
        return out;
    }
    for (const auto row : named->second | std::views::reverse) {
        const Bound& each = bound_[row];
        if (each.seen.begin < at && at < each.seen.end &&
            std::ranges::none_of(out, [&](const Bound* one) {
                return one->whole == each.whole || hides(*one, each, at);
            })) {
            out.push_back(&each);
        }
    }
    return out;
}

std::string ElixirAliases::whole(std::string_view module, std::uint32_t at, bool* sure) const {
    if (const auto said = without_root(module); said.size() != module.size()) {
        return std::string(said);
    }
    const auto first = first_part(module);
    const auto rest = module.substr(first.size());
    if (first == own_module) {
        return std::string(module_at(at)).append(rest);
    }
    const auto meant = of(first, at);
    if (meant.empty()) {
        return std::string(module);
    }
    if (sure != nullptr) {
        *sure = *sure && meant.size() == 1 && meant.front()->sure;
    }
    return meant.front()->whole + std::string(rest);
}

std::string_view ElixirAliases::module_at(std::uint32_t at) const {
    const auto& defs = facts_.defs;
    auto around = analysis::extract::definition_at(facts_, at);
    while (around != kNone && !is_module(defs.kind[around])) {
        around = defs.kind[around] == DefKind::macro ? kNone : defs.parent[around];
    }
    return around == kNone ? unknown : facts_.str(defs.qualified_name[around]);
}

} // namespace ulsp::indexer
