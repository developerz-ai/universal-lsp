// A module or a namespace whose name is a path, called by a part of it: Elixir's `Braces` below
// `alias Shop.Desk.{Braces, Till}`, Clojure's `[shop.desk [braces :as b]]`, `Desk\Till` of PHP
// below `use Shop\Desk` and `Desk.Till` of C# inside `namespace Shop`. The whole name stands at
// none of them, so its last part is looked for as well (run_words), and what stands around that
// says whether it is meant: of Elixir what the names of modules mean there (module_meanings.hpp).
#include "engine/core/error.hpp"
#include "engine/index/queries.hpp"
#include "index/elixir_files.hpp"
#include "index/module_meanings.hpp"
#include "index/name_verdict.hpp"
#include "index/other_case.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::name_byte;
using analysis::graph::NodeKind;
using analysis::index::Row;

namespace {

constexpr std::string_view blanks = " \t\r\n,";

/// What stands between the parts of a name that code may write the end of alone; 0 in a language
/// that has none, or always writes the whole.
char joint(std::string_view language) {
    if (language == "elixir" || language == "clojure" || language == "csharp" ||
        language == "scala") {
        return '.';
    }
    return language == "php" ? '\\' : '\0';
}

/// `Desk.Braces` where that ends at `end`.
std::string_view path_to(std::string_view text, std::size_t end, char dot = '.') {
    auto begin = end;
    while (begin != 0 && (name_byte(text[begin - 1]) || text[begin - 1] == dot)) {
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

/// Whether the namespace `whole` is named by its end up to `end`, and what stands behind that is
/// something it has: `Desk\Till`. By its whole name another search finds it, and `door.Desk.Till`
/// is a member of something.
bool names_what_it_has(const IndexSnapshot& snap, std::string_view whole, std::string_view language,
                       std::string_view text, std::size_t end) {
    const char dot = joint(language);
    const auto past_blanks = [&](std::size_t at) {
        return std::min(text.find_first_not_of(" \t\r\n", at), text.size());
    };
    const auto joined = past_blanks(end); // `Desk . Till`
    if (joined == text.size() || text[joined] != dot) {
        return false;
    }
    const auto begin = past_blanks(joined + 1);
    auto next = begin;
    while (next < text.size() && name_byte(text[next])) {
        ++next;
    }
    const auto path = path_to(text, end, dot);
    if (path == whole || !(dot + std::string(whole)).ends_with(dot + std::string(path))) {
        return false;
    }
    const auto name = text.substr(begin, next - begin);
    const auto named = std::string(whole) + dot + std::string(name);
    const auto in_any_case = [&](std::string_view as) { // `Desk\till` of PHP is its class `Till`
        return std::ranges::any_of(snap.exact(as), [&](Row row) {
            return snap.symbols().language(row) == language &&
                   same_but_for_case(snap.symbols().qualified_name(row), named);
        });
    };
    return !name.empty() && (!named_whole(snap, name, language, named).empty() ||
                             !named_whole(snap, named, language, named).empty() ||
                             (language == "php" && (in_any_case(name) || in_any_case(named))));
}

/// Whether one of `ways` may be the module `subject`.
bool means(const std::vector<ModuleMeanings::Way>& ways, const NameSubject& subject) {
    return std::ranges::any_of(ways, [&](const ModuleMeanings::Way& way) {
        return ModuleMeanings::may_be(way.whole, subject.qualified);
    });
}

} // namespace

std::string_view module_part(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto name = t.name(row);
    const char dot = joint(t.language(row));
    if (dot == '\0' || (t.kind[row] != NodeKind::module && !elixir_module(t, row))) {
        return {};
    }
    const auto cut = name.rfind(dot);
    return cut == std::string_view::npos ? std::string_view{} : name.substr(cut + 1);
}

std::optional<NameVerdict> FileNames::by_module_part(const NameSubject& subject,
                                                     std::uint32_t begin, ParseBudget& budget) {
    const auto size = module_part(snap_, snap_.graph().ref(subject.nodes.front()).row).size();
    const auto end = begin + static_cast<std::uint32_t>(size);
    const std::string_view name = subject.name;
    if (subject.language == "elixir") {
        const auto before = text_.substr(0, end);
        const bool whole =
            before.ends_with(name) &&
            (before.size() == name.size() || !name_byte(before[before.size() - name.size() - 1]));
        // The search for the whole name has that one.
        return whole ? NameVerdict::explained : by_module(subject, end, budget);
    }
    const bool named =
        language_->id() == subject.language &&
        (subject.language == "clojure"
             ? listed_behind(text_, begin, end, name.substr(0, name.size() - size - 1))
             : names_what_it_has(snap_, name, subject.language, text_, end));
    if (!named) {
        return NameVerdict::explained;
    }
    if (!may_ask(begin, budget)) {
        return std::nullopt;
    }
    const auto kind = syntax().at(begin, end).kind;
    const bool code = kind != Place::Kind::text && kind != Place::Kind::quoted;
    return code ? NameVerdict::open : NameVerdict::explained;
}

std::optional<NameVerdict> FileNames::by_directive(const NameSubject& subject, std::uint32_t end) {
    if (language_->id() != "elixir" ||
        !elixir_module(snap_.symbols(), snap_.graph().ref(subject.nodes.front()).row)) {
        return std::nullopt;
    }
    const auto written = path_to(text_, end);
    const auto from = end - static_cast<std::uint32_t>(written.size());
    const auto import = import_at(from, end);
    if (!import) {
        return std::nullopt;
    }
    const auto range = facts_->imports.range[*import].bytes;
    const auto spec = facts_->str(facts_->imports.spec[*import]);
    // Each name in the braces of `Shop.{Low, Till}` is a statement of its own. Of any other the
    // module is the first that it writes: `use Shop.Web, desk: Shop.Till`.
    const auto before = text_.substr(range.begin, from - range.begin);
    const bool its = range.begin == from
                         ? range.end == end
                         : spec == written && before.find_first_of(",.{") == std::string_view::npos;
    if (!its) {
        return std::nullopt;
    }
    const auto ways = modules().of(spec, range.begin);
    return !means(ways, subject)                   ? NameVerdict::explained
           : ways.size() == 1 && ways.front().sure ? NameVerdict::taken
                                                   : NameVerdict::open;
}

std::optional<NameVerdict> FileNames::by_module(const NameSubject& subject, std::uint32_t end,
                                                ParseBudget& budget) {
    const bool code = language_->id() == "elixir";
    if (!code && language_->id() != "heex") {
        return NameVerdict::explained;
    }
    if (const auto said = by_directive(subject, end)) {
        return said;
    }
    const auto written = path_to(text_, end);
    const auto from = end - static_cast<std::uint32_t>(written.size());
    const auto ref = reference(std::string(written), from);
    if (ref && facts_->refs.context[*ref] != analysis::extract::RefContext::import &&
        reach_of(subject, *ref).listed) {
        return NameVerdict::known;
    }
    // Most that end so are another's, by what is written there. Not where the tree has to tell what
    // stands before it: in a `scope "/", Shop do`, and in a name over two lines.
    const auto before = text_.substr(0, from);
    const auto last = before.find_last_not_of(" \t\r\n");
    const bool split = last != std::string_view::npos && last + 1 != from && before[last] == '.';
    if (!split && !(code && modules().routes()) && !means(modules().of(written, from), subject)) {
        return NameVerdict::explained;
    }
    const auto* there = modules().places();
    if (there == nullptr) {
        paid_ = paid_ || budget.take(text_.size());
        if (!paid_) {
            return std::nullopt;
        }
        auto read = module_places(*language_, snap_.languages(), text_, stop_);
        if (!read && !analysis::parse::TimeLimit::reached()) {
            throw core::Cancelled("indexer::FileNames", "stopped while reading a file's modules",
                                  "none: the request was cancelled");
        }
        if (!read) {
            return NameVerdict::open; // the file's time is up, and in_time() says so
        }
        there = &modules().read(std::move(*read));
    }
    const auto& places = there->places;
    const auto next = std::ranges::lower_bound(places, end, {}, &ModulePlace::begin);
    // None ends here in a comment, a string, `:Till`, `as: Till`, a `defmodule` and `Till.Low`.
    if (next == places.begin() || std::prev(next)->end != end || !std::prev(next)->items.empty()) {
        return NameVerdict::explained;
    }
    return means(modules().of(*std::prev(next)), subject) ? NameVerdict::open
                                                          : NameVerdict::explained;
}

} // namespace ulsp::indexer
