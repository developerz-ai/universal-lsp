#include "index/module_meanings.hpp"

#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::kNone;
using Way = ModuleMeanings::Way;
using Kind = ModulePlace::Kind;

static constexpr std::string_view blank = " \t\r\n";

bool module_name(std::string_view name, bool dots) {
    bool first = true;
    for (const char c : name) {
        const bool upper = c >= 'A' && c <= 'Z';
        const bool other = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        if (first ? !upper : !(upper || other || (dots && c == '.'))) {
            return false;
        }
        first = c == '.';
    }
    return !first;
}

bool in_a_body(const analysis::extract::FileFacts& facts, std::uint32_t at) {
    using analysis::extract::DefKind;
    const auto around = analysis::extract::definition_at(facts, at);
    const auto kind = around == kNone ? DefKind::module : facts.defs.kind[around];
    return kind == DefKind::macro || kind == DefKind::function;
}

ModuleMeanings::ModuleMeanings(const IndexSnapshot& snap, std::uint32_t file,
                               const analysis::extract::FileFacts& facts, std::string_view text,
                               Handed handed)
    : snap_(snap), file_(file), facts_(facts), text_(text), handed_(std::move(handed)),
      aliases_(facts, text) {}

bool ModuleMeanings::may_be(std::string_view whole, std::string_view subject) {
    return whole.starts_with(ElixirAliases::unknown)
               ? subject.ends_with(whole.substr(ElixirAliases::unknown.size()))
               : whole == subject;
}

bool ModuleMeanings::routes() {
    if (!routes_) {
        routes_ = has_word(text_, "scope");
    }
    return *routes_;
}

std::vector<Way> ModuleMeanings::of(std::string_view path, std::uint32_t at) {
    std::vector<Way> out;
    const auto bare = without_root(path);
    if (bare.size() != path.size()) {
        out.push_back({.whole = std::string(bare)});
        return out;
    }
    const auto first = first_part(path);
    const auto rest = path.substr(first.size());
    const auto known = [](std::string_view whole) {
        return !whole.starts_with(ElixirAliases::unknown);
    };
    const auto bound = aliases_.of(first, at);
    for (const auto* each : bound) {
        const bool in_a_quote = each->statement != kNone && quoted(each->statement);
        out.push_back(
            {.whole = each->whole + std::string(rest),
             .bound = true,
             .given = each->given,
             .sure = each->sure && !in_a_quote && bound.size() == 1 && known(each->whole)});
    }
    if (!bound.empty()) {
        return out;
    }
    const auto itself = aliases_.whole(path, at); // `__MODULE__.Low` too
    out.push_back({.whole = itself, .sure = known(itself)});
    const bool here = quoted(at);
    const bool code = facts_.language == "elixir"; // else a page, which has those of its module
    if (code && !here && !uses_macros()) {
        return out;
    }
    for (const HandedAlias& each :
         std::ranges::equal_range(handed_(), first, {}, &HandedAlias::name)) {
        const bool own = each.macro == file_;
        if (!code || (own ? here : each.macro != kNone && uses_macros())) {
            auto whole = each.whole + std::string(rest);
            out.front().sure = out.front().sure && whole == itself;
            out.push_back(
                {.whole = std::move(whole), .bound = true, .given = each.given, .sure = false});
        }
    }
    return out;
}

std::vector<Way> ModuleMeanings::of(const ModulePlace& place) {
    std::string path(text_.substr(place.begin, place.end - place.begin));
    std::erase_if(path, [](char c) { return blank.find(c) != std::string_view::npos; });
    if (place.kind == Kind::plain) {
        return of(path, place.at);
    }
    Way out = before(place);
    if (place.kind == Kind::routed) { // unless the workspace has a `scope` of its own
        out.sure =
            out.sure && std::ranges::none_of(snap_.exact("scope"), [&](analysis::index::Row row) {
                const auto& t = snap_.symbols();
                return t.kind[row] == analysis::graph::NodeKind::macro && t.name(row) == "scope" &&
                       t.language(row) == "elixir";
            });
    }
    out.whole.append(".").append(
        place.kind == Kind::routed ? aliases_.whole(path, place.at, &out.sure) : path);
    return {std::move(out)};
}

Way ModuleMeanings::before(const ModulePlace& place) const {
    const bool own = place.before.front().starts_with("__MODULE__");
    Way out;
    for (const auto each : place.before) {
        const bool names = own ? !quoted(place.at) : module_name(each, true);
        out.whole.append(out.whole.empty() ? "" : ".")
            .append(names ? aliases_.whole(each, place.at, &out.sure)
                          : std::string(ElixirAliases::unknown));
    }
    return out;
}

bool ModuleMeanings::uses_macros() {
    if (!uses_macros_) {
        const auto& imports = facts_.imports;
        uses_macros_ = false;
        for (std::uint32_t i = 0; i < imports.size() && !*uses_macros_; ++i) {
            const auto at = imports.range[i].bytes.begin;
            const auto module = imports.bound_count[i] == 0
                                    ? aliases_.whole(facts_.str(imports.spec[i]), at)
                                    : std::string{};
            for (const auto name : {std::string_view(module), last_part(module)}) {
                uses_macros_ =
                    *uses_macros_ ||
                    (!module.empty() && !named_whole(snap_, name, "elixir", module).empty());
            }
        }
    }
    return *uses_macros_;
}

} // namespace ulsp::indexer
