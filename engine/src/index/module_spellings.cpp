#include "index/module_spellings.hpp"

#include "index/elixir_aliases.hpp"
#include "index/elixir_files.hpp"
#include "index/file_text.hpp"
#include "index/known_words.hpp"
#include "index/module_places.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::index::Row;
using How = ModuleSpelling::How;
using Kind = ModulePlace::Kind;

/// The places of one file.
class Reading {
public:
    Reading(const IndexSnapshot& snap, const RenamedModule& subject,
            const std::vector<HandedAlias>& handed, std::uint32_t file, std::string_view text,
            const FileFacts& facts, const ModulePlaces& read)
        : snap_(snap), subject_(subject), handed_(handed), file_(file), text_(text), facts_(facts),
          read_(read), aliases_(facts, text), lines_(text) {}

    void into(std::vector<ModuleSpelling>& out) {
        for (const ModulePlace& place : read_.places) {
            if (auto told = tell(place)) {
                out.push_back(std::move(*told));
            }
        }
    }

private:
    /// One thing that the first word of a name may mean.
    struct Way {
        std::string whole;
        bool bound = false; // else it is the module's own name
        bool given = false; // the statement says the word itself, by `as:`
        bool sure = true;
    };

    std::optional<ModuleSpelling> tell(const ModulePlace& place) {
        auto begin = place.begin;
        auto word = text_.substr(begin, place.end - begin);
        if (word.find_first_of(blank) != std::string_view::npos) {
            return in_pieces(place, word);
        }
        if (place.kind != Kind::plain) {
            return behind(place, word);
        }
        std::vector<Way> ways;
        if (word.starts_with(root)) { // `Elixir.Shop.Till`: whatever is bound there
            begin += static_cast<std::uint32_t>(root.size());
            word.remove_prefix(root.size());
            ways.push_back({.whole = std::string(first_part(word))});
        } else {
            ways = ways_of(first_part(word), place.at);
        }
        for (const Way& way : ways) {
            if (auto told = by(place, begin, word, way)) {
                return told;
            }
        }
        // `alias Shop.Till` is to bind the word, and here it is another module's.
        const auto last = last_part(subject_.now);
        return last != last_part(subject_.whole) && first_part(word) == last && binds_ours(place.at)
                   ? std::optional(said(place.begin, word, How::taken, {}))
                   : std::nullopt;
    }

    std::vector<Way> ways_of(std::string_view first, std::uint32_t at) {
        std::vector<Way> out;
        const auto bound = aliases_.of(first, at);
        for (const auto* each : bound) {
            const bool quoted = each->statement != kNone && read_.quoted(each->statement);
            out.push_back({.whole = each->whole,
                           .bound = true,
                           .given = each->given,
                           .sure = each->sure && !quoted && bound.size() == 1});
        }
        if (!bound.empty()) {
            return out;
        }
        out.push_back({.whole = std::string(first)});
        for (const HandedAlias& each : handed_) {
            if (each.name == first && reaches(each, at)) {
                out.push_back(
                    {.whole = each.whole, .bound = true, .given = each.given, .sure = false});
            }
        }
        return out;
    }

    /// Whether code at `at` may have what another statement binds, one that it does not see.
    bool reaches(const HandedAlias& each, std::uint32_t at) {
        if (facts_.language != "elixir") {
            return true;
        }
        return each.macro == file_ ? read_.quoted(at) : each.macro != kNone && uses_macros();
    }

    /// Whether the file has macros of a module of this workspace at hand.
    bool uses_macros() {
        if (!uses_macros_) {
            const auto& imports = facts_.imports;
            uses_macros_ = false;
            for (std::uint32_t i = 0; i < imports.size() && !*uses_macros_; ++i) {
                const auto at = imports.range[i].bytes.begin;
                const auto module = imports.bound_count[i] == 0
                                        ? aliases_.whole(facts_.str(imports.spec[i]), at)
                                        : std::string{};
                for (const auto name : {std::string_view(module), last_part(module)}) {
                    uses_macros_ = *uses_macros_ ||
                                   (!module.empty() &&
                                    !named_whole(snap_, name, facts_.language, module).empty());
                }
            }
        }
        return *uses_macros_;
    }

    /// Whether the last word of the module's name is bound to it for code at `at`, by a statement
    /// that says no other: the new one will be.
    bool binds_ours(std::uint32_t at) const {
        const auto bound = aliases_.of(last_part(subject_.whole), at);
        return std::ranges::any_of(bound, [&](const ElixirAliases::Bound* each) {
            return each->whole == subject_.whole && !each->given;
        });
    }

    /// How many of the modules named by `whole`, or of `items` in it, are renamed with this one.
    std::size_t along(const std::string& whole, const ModulePlace& place) const {
        return place.items.empty()
                   ? static_cast<std::size_t>(subject_.takes_along(whole) ? 1 : 0)
                   : static_cast<std::size_t>(
                         std::ranges::count_if(place.items, [&](std::string_view item) {
                             return subject_.takes_along(whole + "." + std::string(item));
                         }));
    }

    std::optional<ModuleSpelling> by(const ModulePlace& place, std::uint32_t begin,
                                     std::string_view word, const Way& way) {
        const auto first = first_part(word);
        const auto whole = way.whole + std::string(word.substr(first.size()));
        if (whole.starts_with(ElixirAliases::unknown)) {
            return subject_.whole.ends_with(whole.substr(1))
                       ? std::optional(said(begin, word, How::unwritten, {}))
                       : std::nullopt;
        }
        if (!within_module(whole, subject_.whole)) {
            return std::nullopt;
        }
        const auto ours = along(whole, place);
        const bool all = ours == std::max<std::size_t>(place.items.size(), 1);
        const bool through = way.whole == subject_.whole && way.bound;
        if (!all && (through || ours != 0)) {
            return said(begin, word, How::unwritten, {}); // `Till.Far`, of a module of its own
        }
        if (!all || (through && way.given) || way.whole.size() > subject_.whole.size()) {
            return std::nullopt;
        }
        const auto rest = std::string_view(subject_.whole).substr(way.whole.size());
        const auto as = word.substr(0, first.size() + rest.size());
        const bool beside = !through && subject_.now.size() > way.whole.size() &&
                            within_module(subject_.now, way.whole);
        const auto now = through  ? std::string(last_part(subject_.now))
                         : beside ? std::string(first) + subject_.now.substr(way.whole.size())
                                  : subject_.now;
        if (first_part(now) != first && !aliases_.of(first_part(now), place.at).empty()) {
            return said(begin, as, How::taken, now);
        }
        return now == as
                   ? std::nullopt
                   : std::optional(said(begin, as, way.sure ? How::proven : How::unproven, now));
    }

    /// `Till` of `Shop.{Low, Till}`, of `__MODULE__.Till` and of a route in a `scope "/", Shop`.
    std::optional<ModuleSpelling> behind(const ModulePlace& place, std::string_view word) {
        const bool own = place.before.front().starts_with(own_module);
        std::string around;
        bool sure = true;
        for (const auto each : place.before) {
            const bool names = own ? !read_.quoted(place.at) : module_name(each, true);
            around += (around.empty() ? "" : ".") + (names ? aliases_.whole(each, place.at, &sure)
                                                           : std::string(ElixirAliases::unknown));
        }
        const auto whole = around + "." +
                           (place.kind == Kind::routed ? aliases_.whole(word, place.at, &sure)
                                                       : std::string(word));
        if (whole.starts_with(ElixirAliases::unknown)) {
            return subject_.whole.ends_with(whole.substr(1))
                       ? std::optional(said(place.begin, word, How::unwritten, {}))
                       : std::nullopt;
        }
        if (!within_module(whole, subject_.whole)) {
            return std::nullopt;
        }
        const bool all = along(whole, place) == std::max<std::size_t>(place.items.size(), 1);
        if (within_module(around, subject_.whole)) {
            const bool told =
                place.kind == Kind::behind && !own; // `Shop.Till` of `Shop.Till.{Low}`
            return all || told ? std::nullopt
                               : std::optional(said(place.begin, word, How::unwritten, {}));
        }
        if (!all) {
            return std::nullopt;
        }
        const auto as = std::string_view(subject_.whole).substr(around.size() + 1);
        const bool beside =
            subject_.now.size() > around.size() + 1 && within_module(subject_.now, around);
        if (!beside || !word.starts_with(as)) {
            return said(place.begin, word, How::unwritten, {});
        }
        const auto now = subject_.now.substr(around.size() + 1);
        return now == as ? std::nullopt
                         : std::optional(said(place.begin, word.substr(0, as.size()),
                                              sure ? How::proven : How::unproven, now));
    }

    /// `Shop.\n  Till`: what is written over is one word or nothing.
    std::optional<ModuleSpelling> in_pieces(const ModulePlace& place, std::string_view word) {
        std::string joined(word);
        std::erase_if(joined, [](char c) { return blank.find(c) != std::string_view::npos; });
        const auto whole = aliases_.whole(joined, place.at);
        return within_module(whole, subject_.whole) && subject_.takes_along(whole)
                   ? std::optional(said(place.begin, word, How::unwritten, {}))
                   : std::nullopt;
    }

    /// `as` at `begin` is to be `now`. What stands before the name that the module's statement says
    /// is not written over: whoever finds the name in the text finds that alone.
    ModuleSpelling said(std::uint32_t begin, std::string_view as, How how, std::string now) {
        const auto lead = as.size() - std::min(as.size(), subject_.name.size());
        if (!now.empty() && as.substr(lead) == subject_.name &&
            now == std::string(as.substr(0, lead)) + subject_.renamed) {
            begin += static_cast<std::uint32_t>(lead);
            as = as.substr(lead);
            now = subject_.renamed;
        }
        return {lines_.use(file_, begin, as.size()), how, std::string(as), std::move(now)};
    }

    static constexpr std::string_view blank = " \t\r\n";
    static constexpr std::string_view root = "Elixir.";
    static constexpr std::string_view own_module = "__MODULE__";

    const IndexSnapshot& snap_;
    const RenamedModule& subject_;
    const std::vector<HandedAlias>& handed_;
    std::uint32_t file_;
    std::string_view text_;
    const FileFacts& facts_;
    const ModulePlaces& read_;
    ElixirAliases aliases_;
    Lines lines_;
    std::optional<bool> uses_macros_;
};

} // namespace

std::optional<bool> module_may_be_called(const IndexSnapshot& snap, Row row,
                                         std::string_view name) {
    const auto& t = snap.symbols();
    return elixir_module(t, row)
               ? std::optional(module_name(name, t.qualified_name(row) == t.name(row)))
               : std::nullopt;
}

std::vector<ModuleSpelling> module_spellings(const IndexSnapshot& snap, std::uint32_t node,
                                             std::string_view new_name, const NameScan& scan) {
    std::vector<ModuleSpelling> out;
    const Row row = snap.graph().ref(node).row;
    if (row == kNoIndex) {
        return out;
    }
    if (!elixir_module(snap.symbols(), row)) {
        return namespace_ends(snap, row, scan);
    }
    const RenamedModule subject(snap, node, new_name);
    const ElixirFiles files(snap, scan, subject);
    const auto last = last_part(subject.whole);
    KnownWords known(snap, scan, {last});
    std::optional<std::vector<HandedAlias>> handed; // most modules are named nowhere else
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (!ElixirFiles::holds_code(record) || !known.may_have_one(file)) {
            continue;
        }
        const FileText text(scan, record.path);
        if (!has_word(text.view(), last)) {
            continue;
        }
        const auto facts = files.facts(record, text.view());
        const auto read = files.places(record, text.view());
        if (!handed) {
            handed = files.handed();
        }
        Reading(snap, subject, *handed, file, text.view(), *facts, read).into(out);
    }
    return out;
}

} // namespace ulsp::indexer
