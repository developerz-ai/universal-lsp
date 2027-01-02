#include "index/elixir_aliases.hpp"

#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <map>
#include <optional>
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

/// Whether the statement says the name itself, `as: Till`, and not a comment in it.
bool gives_a_name(std::string_view statement) {
    for (std::size_t at = 0; at < statement.size(); ++at) {
        if (statement[at] == '#') {
            at = std::min(statement.find('\n', at), statement.size());
        } else if (statement.substr(at).starts_with("as:") &&
                   (at == 0 || !name_byte(statement[at - 1]))) {
            return true;
        }
    }
    return false;
}

/// Whether another part of a block begins with `code`, whose names the parts before it do not give
/// it: `else` behind a `do`, and what follows the parenthesis of a `do: (alias Till; Till.open())`.
bool begins_a_part(std::string_view code) {
    constexpr std::array<std::string_view, 4> parts{"else", "rescue", "catch", "after"};
    return code.starts_with(')') || std::ranges::any_of(parts, [&](std::string_view part) {
               return code.starts_with(part) &&
                      (code.size() == part.size() || !name_byte(code[part.size()]));
           });
}

/// A line that begins so, and how far in that stands.
struct Part {
    std::uint32_t at = 0;
    std::uint32_t indent = 0;
};

std::vector<Part> parts_of(std::string_view text) {
    std::vector<Part> out;
    for (std::size_t line = 0; line < text.size();) {
        const auto first = text.find_first_not_of(" \t", line);
        if (first != std::string_view::npos && begins_a_part(text.substr(first))) {
            out.push_back(
                {static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(first - line)});
        }
        const auto end = text.find('\n', line);
        line = end == std::string_view::npos ? text.size() : end + 1;
    }
    return out;
}

/// Where the part of a block ends that a statement stands in, as far as that is told without the
/// tree: at a line that begins another and stands less far in, or on its own line.
class EndOfPart {
public:
    explicit EndOfPart(std::string_view text) : text_(text), parts_(parts_of(text)) {}

    /// Of what is bound at `begin`, which is not before the last that was asked of.
    std::uint32_t of(std::uint32_t begin) {
        if (begin >= text_.size()) {
            return 0; // nothing is known of a text that is not at hand
        }
        if (text_[begin] >= 'A' && text_[begin] <= 'Z') { // one of `alias Shop.{Low, Till}`
            const auto brace = std::min<std::size_t>(text_.rfind('{', begin), begin);
            const auto line = text_.substr(0, brace).rfind('\n') + 1; // npos + 1 is 0
            const auto statement = text_.substr(line, brace - line).find("alias");
            begin = statement == std::string_view::npos
                        ? begin
                        : static_cast<std::uint32_t>(line + statement);
        }
        const auto line = text_.substr(0, begin).rfind('\n') + 1; // npos + 1 is 0
        const auto first = text_.find_first_not_of(" \t", line);
        if (first != begin) { // `if ok do alias Shop.Till else ...`
            if (const auto end = on_its_line(begin)) {
                return *end;
            }
        }
        const auto column = first - line + (first == begin ? 0 : 1);
        auto& known = by_column_.try_emplace(column, 0).first->second;
        if (known <= begin) { // else the next one of those is the same
            const auto next = std::ranges::upper_bound(parts_, begin, {}, &Part::at);
            const auto end = std::find_if(next, parts_.end(),
                                          [&](const Part& part) { return part.indent < column; });
            known = end == parts_.end() ? kNone : end->at;
        }
        return known;
    }

private:
    std::optional<std::uint32_t> on_its_line(std::uint32_t begin) const {
        int open = 0;
        for (auto at = begin; at < text_.size() && text_[at] != '\n'; ++at) {
            open += text_[at] == '(' ? 1 : 0;
            if (text_[at] == ')' && open != 0) {
                --open;
            } else if (!name_byte(text_[at - 1]) && begins_a_part(text_.substr(at))) {
                return at;
            }
        }
        return std::nullopt;
    }

    std::string_view text_;
    std::vector<Part> parts_;
    std::map<std::size_t, std::uint32_t> by_column_; // the one found last
};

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
    : facts_(facts) {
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
                              .statement = statement.begin,
                              .given = gives_a_name(said)});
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
                          .whole = std::move(whole)});
    }
    std::ranges::stable_sort(bound_, {}, [](const Bound& each) { return each.seen.begin; });
    EndOfPart ends(bound_.empty() ? std::string_view{} : text);
    for (Bound& each : bound_) {
        each.sure_to = ends.of(each.seen.begin);
    }
    for (std::uint32_t i = 0; i < bound_.size(); ++i) {
        // `alias S.Till` below `alias Shop, as: S`: what it stands on is above it, and known.
        Bound& each = bound_[i];
        if (each.statement != kNone) {
            each.whole = whole(each.whole, each.statement, &each.sure);
        }
        by_name_[each.name].push_back(i);
    }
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
        if (each.seen.begin >= at || at >= each.seen.end) {
            continue;
        }
        if (std::ranges::find(out, each.whole, [](const Bound* one) { return one->whole; }) ==
            out.end()) {
            out.push_back(&each);
        }
        if (at < each.sure_to) {
            break; // which hides all before it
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
        *sure = *sure && meant.size() == 1 && meant.front()->sure && at < meant.front()->sure_to;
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
