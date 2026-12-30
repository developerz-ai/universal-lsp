// A module whose name is a path, called by a part of it: `Braces` below `alias Shop.Desk.{Braces,
// Till}`, `Desk.Braces` below `alias Shop.Desk`, and Clojure's `[shop.desk [braces :as b]]`. The
// whole name stands at none of them, so its last part is looked for as well (run_words), and what
// the path there is in full says whether the module is meant.
#include "engine/index/queries.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::indexer {

using analysis::graph::names_type;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

constexpr std::string_view blanks = " \t\r\n,";

/// `Desk.Braces` where that ends at `end`.
std::string_view path_to(std::string_view text, std::size_t end) {
    auto begin = end;
    while (begin != 0 &&
           (analysis::extract::name_byte(text[begin - 1]) || text[begin - 1] == '.')) {
        --begin;
    }
    return text.substr(begin, end - begin);
}

/// Where the bracket opens that `at` is in; nothing where that is not near.
std::optional<std::size_t> opened_before(std::string_view text, std::size_t at) {
    constexpr std::size_t furthest = 4000;
    std::size_t closed = 0;
    for (auto i = at; i != 0 && at - i < furthest; --i) {
        const char c = text[i - 1];
        if (std::string_view(")]}").find(c) != std::string_view::npos) {
            ++closed;
        } else if (std::string_view("([{").find(c) != std::string_view::npos && closed-- == 0) {
            return i - 1;
        }
    }
    return std::nullopt;
}

/// Whether the word at [begin, end) is one of a list that starts with `prefix`, or the first of a
/// list in that: `(:require [shop.desk [braces :as b] till])`.
bool listed_behind(std::string_view text, std::size_t begin, std::size_t end,
                   std::string_view prefix) {
    const auto alone = [&](std::size_t at) {
        return at >= text.size() || (blanks.find(text[at]) != std::string_view::npos) ||
               std::string_view("()[]").find(text[at]) != std::string_view::npos;
    };
    if (begin == 0 || !alone(begin - 1) || !alone(end)) {
        return false; // `till/braces`, `braces-of`
    }
    const auto starts = [&](std::size_t list) {
        const auto first = text.find_first_not_of(blanks, list + 1);
        return first != std::string_view::npos && first != begin &&
               text.substr(first).starts_with(prefix) && alone(first + prefix.size());
    };
    const auto inner = opened_before(text, begin);
    const auto outer = inner ? opened_before(text, *inner) : std::nullopt;
    const bool heads = inner && text.find_first_not_of(blanks, *inner + 1) == begin;
    return (inner && starts(*inner)) || (heads && outer && starts(*outer));
}

} // namespace

std::string_view module_part(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto language = t.language(row);
    if ((language != "elixir" && language != "clojure") ||
        (t.kind[row] != NodeKind::module && !names_type(t.kind[row]))) {
        return {};
    }
    const auto name = t.name(row);
    const auto last = last_part(name);
    return last.size() == name.size() ? std::string_view{} : last;
}

NameVerdict FileNames::by_module_path(const NameSubject& subject, std::uint32_t begin) {
    const auto part = last_part(subject.name);
    const auto end = begin + static_cast<std::uint32_t>(part.size());
    const auto here = language_->id();
    if (here == "clojure") {
        const auto prefix =
            std::string_view(subject.name)
                .substr(0, subject.name.size() - std::min(subject.name.size(), part.size() + 1));
        return listed_behind(text_, begin, end, prefix) ? NameVerdict::open
                                                        : NameVerdict::explained;
    }
    if (here != "elixir" && here != "heex") {
        return NameVerdict::explained;
    }
    const auto written = path_to(text_, end);
    const auto from = end - static_cast<std::uint32_t>(written.size());
    const auto before = text_.substr(0, from);
    const auto behind = text_.substr(end);
    const bool atom = before.ends_with(':') && !before.ends_with("::");
    // `Desk.Braces.Row`, `Desk.Braces.{Row, Leg}`: modules below it.
    const bool goes_on = behind.size() > 1 && behind.front() == '.' &&
                         (behind[1] == '{' || module_written(behind.substr(1)));
    const auto code = before.substr(0, before.find_last_not_of(" \t\r\n") + 1);
    if (!module_written(written) || atom || goes_on || behind.starts_with(':') ||
        code.ends_with("as:") || !named_at(begin).empty() ||
        (written == subject.name && written != part)) { // the search for the whole name has it
        return NameVerdict::explained;
    }
    auto path = written;
    if (const auto import = import_at(from, end)) {
        const auto range = facts_->imports.range[*import].bytes;
        if (range.begin == from && range.end == end) { // in the braces of `Shop.Desk.{Braces}`
            path = facts_->str(facts_->imports.spec[*import]);
        }
    }
    // An alias this file does not write: a page has those of who renders it, and `use Shop.Web`
    // runs a macro of this workspace, which may give one.
    const auto given_aliases = [&] {
        const auto& imports = facts_->imports;
        bool runs_ours = here != "elixir";
        for (std::uint32_t i = 0; i < imports.size() && !runs_ours; ++i) {
            runs_ours = imports.bound_count[i] == 0 && !outside(facts_->str(imports.spec[i]));
        }
        return runs_ours;
    };
    const auto whole = module_named(path, from);
    if (!whole.empty() && whole != subject.qualified) {
        const bool cut = whole == path && subject.qualified.ends_with("." + whole);
        if (!cut || !given_aliases()) {
            return NameVerdict::explained;
        }
    }
    const auto ref = reference(std::string(written), from);
    return ref && reach_of(subject, *ref).listed ? NameVerdict::known : NameVerdict::open;
}

} // namespace ulsp::indexer
