#include "index/module_spellings.hpp"

#include "index/elixir_aliases.hpp"
#include "index/elixir_files.hpp"
#include "index/file_text.hpp"
#include "index/known_words.hpp"
#include "index/module_meanings.hpp"
#include "index/module_places.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;
using How = ModuleSpelling::How;
using Kind = ModulePlace::Kind;

/// The places of one file.
class Reading {
public:
    /// `text` is what `meanings` are of, whose places are read.
    Reading(const RenamedModule& subject, std::uint32_t file, std::string_view text,
            ModuleMeanings& meanings)
        : subject_(subject), file_(file), text_(text), meanings_(meanings),
          aliases_(meanings.aliases()), lines_(text) {}

    void into(std::vector<ModuleSpelling>& out) {
        const auto* read = meanings_.places();
        if (read == nullptr) {
            return;
        }
        for (const ModulePlace& place : read->places) {
            if (auto told = tell(place)) {
                out.push_back(std::move(*told));
            }
        }
    }

private:
    using Way = ModuleMeanings::Way;

    std::optional<ModuleSpelling> tell(const ModulePlace& place) {
        const auto written = text_.substr(place.begin, place.end - place.begin);
        if (written.find_first_of(" \t\r\n") != std::string_view::npos) {
            return in_pieces(place, written);
        }
        if (place.kind != Kind::plain) {
            return behind(place, written);
        }
        const auto word = without_root(written);
        if (const auto root = written.size() - word.size(); root != 0) { // no alias is asked of it
            return by(place, place.begin + static_cast<std::uint32_t>(root), word,
                      {.whole = std::string(first_part(word)), .rooted = true});
        }
        for (const Way& way : meanings_.of(first_part(word), place.at)) {
            if (auto told = by(place, place.begin, word, way)) {
                return told;
            }
        }
        // `alias Shop.Till` is to bind the word, and here it is another module's.
        const auto last = last_part(subject_.now);
        return last != last_part(subject_.whole) && first_part(word) == last && binds_ours(place.at)
                   ? std::optional(said(place.begin, word, How::taken, {}))
                   : std::nullopt;
    }

    /// Whether the last word of the module's name is bound to it for code at `at`, by a statement
    /// that says no other: the new one will be. One of a macro that the file runs gives way to what
    /// the file itself binds the new word to.
    bool binds_ours(std::uint32_t at) {
        const auto last = last_part(subject_.whole);
        const auto bound = aliases_.of(last, at);
        if (std::ranges::any_of(bound, [&](const ElixirAliases::Bound* each) {
                return each->whole == subject_.whole && !each->given;
            })) {
            return true;
        }
        return aliases_.of(last_part(subject_.now), at).empty() &&
               std::ranges::any_of(meanings_.of(last, at), [&](const Way& way) {
                   return way.bound && !way.given && way.whole == subject_.whole;
               });
    }

    /// How many of the modules named by `whole`, or of `items` in it, `is_one` says it of.
    template <class IsOne>
    static std::size_t named(const std::string& whole, const ModulePlace& place,
                             const IsOne& is_one) {
        return place.items.empty() ? static_cast<std::size_t>(is_one(whole) ? 1 : 0)
                                   : static_cast<std::size_t>(std::ranges::count_if(
                                         place.items, [&](std::string_view item) {
                                             return is_one(whole + "." + std::string(item));
                                         }));
    }

    /// Those that are renamed with this one.
    std::size_t along(const std::string& whole, const ModulePlace& place) const {
        return named(whole, place,
                     [&](const std::string& module) { return subject_.takes_along(module); });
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
        const auto untold = named(
            whole, place, [&](const std::string& module) { return subject_.is_untold(module); });
        const auto ours = along(whole, place) + untold;
        const bool all = ours == std::max<std::size_t>(place.items.size(), 1);
        const bool through = way.whole == subject_.whole && way.bound;
        const bool carried = way.bound && subject_.takes_along(way.whole);
        const bool kept = through && way.given; // `S.Far` below `alias Shop, as: S`
        if ((!all && (carried || ours != 0)) || (kept && untold != 0)) {
            return said(begin, word, How::unwritten, {}); // `Till.Far`, of a module of its own
        }
        if (!all || kept || way.whole.size() > subject_.whole.size()) {
            return std::nullopt;
        }
        const auto rest = std::string_view(subject_.whole).substr(way.whole.size());
        const auto as = word.substr(0, first.size() + rest.size());
        const bool beside = !through && subject_.now.size() > way.whole.size() &&
                            within_module(subject_.now, way.whole);
        const auto now = through  ? std::string(last_part(subject_.now))
                         : beside ? std::string(first) + subject_.now.substr(way.whole.size())
                                  : subject_.now;
        // `alias Old, as: Shop` makes `Shop.One` another's, and it may be what `Shop` means here.
        const bool bound = first_part(now) == first
                               ? way.bound && !through && !beside
                               : !aliases_.of(first_part(now), place.at).empty();
        if (!way.rooted && bound) {
            return said(begin, as, How::taken, now);
        }
        return now == as
                   ? std::nullopt
                   : std::optional(said(
                         begin, as, way.sure && untold == 0 ? How::proven : How::unproven, now));
    }

    /// `Till` of `Shop.{Low, Till}`, of `__MODULE__.Till` and of a route in a `scope "/", Shop`.
    std::optional<ModuleSpelling> behind(const ModulePlace& place, std::string_view word) {
        const bool own = place.before.front().starts_with("__MODULE__");
        const std::string around = meanings_.before(place).whole;
        const Way way = meanings_.of(place).front();
        const std::string& whole = way.whole;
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
                                              way.sure ? How::proven : How::unproven, now));
    }

    /// `Shop.\n  Till`: what is written over is one word or nothing.
    std::optional<ModuleSpelling> in_pieces(const ModulePlace& place, std::string_view word) {
        const auto ways = meanings_.of(place);
        return std::ranges::any_of(ways,
                                   [&](const Way& way) {
                                       return within_module(way.whole, subject_.whole) &&
                                              (subject_.takes_along(way.whole) ||
                                               subject_.is_untold(way.whole));
                                   })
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

    const RenamedModule& subject_;
    std::uint32_t file_;
    std::string_view text_;
    ModuleMeanings& meanings_;
    const ElixirAliases& aliases_;
    Lines lines_;
};

} // namespace

std::optional<bool> module_may_be_called(const IndexSnapshot& snap, Row row,
                                         std::string_view name) {
    const auto& t = snap.symbols();
    return elixir_module(t, row)
               ? std::optional(module_name(name, t.qualified_name(row) == t.name(row)))
               : std::nullopt;
}

std::string_view less_its_mark(std::string_view old_name, std::string_view new_name) {
    const auto marked = [](std::string_view name) {
        return name.size() > 1 && (name.back() == '?' || name.back() == '!');
    };
    return new_name.substr(0, new_name.size() - (marked(old_name) && marked(new_name) ? 1U : 0U));
}

std::vector<ModuleSpelling> module_spellings(const IndexSnapshot& snap, std::uint32_t node,
                                             std::string_view new_name, const NameScan& scan) {
    std::vector<ModuleSpelling> out;
    const Row row = snap.graph().ref(node).row;
    if (row == kNoIndex || !elixir_module(snap.symbols(), row)) {
        return out;
    }
    const RenamedModule subject(snap, node, new_name);
    const ElixirFiles files(snap, scan, subject);
    // The new one too: who runs a macro that binds the old one may mean another module by it.
    const auto last = last_part(subject.whole);
    const auto next = last_part(subject.now);
    KnownWords known(snap, scan, {last, next});
    std::optional<std::vector<HandedAlias>> handed; // most modules are named nowhere else
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (!ElixirFiles::holds_code(record) || !known.may_have_one(file)) {
            continue;
        }
        const FileText text(scan, record.path);
        if (!has_word(text.view(), last) && !has_word(text.view(), next)) {
            continue;
        }
        const auto facts = files.facts(record, text.view());
        ModuleMeanings meanings(snap, file, *facts, text.view(),
                                [&]() -> const std::vector<HandedAlias>& {
                                    if (!handed) {
                                        handed = files.handed();
                                    }
                                    return *handed;
                                });
        meanings.read(files.places(record, text.view()));
        Reading(subject, file, text.view(), meanings).into(out);
    }
    return out;
}

} // namespace ulsp::indexer
