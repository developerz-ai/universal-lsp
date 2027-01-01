#include "analysis/extract/code_words.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/parse/time_limit.hpp"
#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/fixed_names.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/contracts.hpp"
#include "index/file_now.hpp"
#include "index/file_text.hpp"
#include "index/name_subject.hpp"
#include "index/name_syntax.hpp"
#include "index/parse_budget.hpp"
#include "index/reserved_words.hpp"
#include "index/short_names.hpp"
#include "index/text_lines.hpp"
#include "index/type_scopes.hpp"

#include <algorithm>
#include <map>
#include <memory_resource>
#include <set>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::extract::FileFacts;
using analysis::extract::kNone;
using analysis::extract::Visibility;
using analysis::index::Row;
using analysis::index::SymbolTable;
namespace modifier = analysis::extract::modifier;

constexpr std::string_view kAnother = "choose another name";

const FileFacts& facts_of(const IndexSnapshot& snap, std::uint32_t file) {
    return snap.files()[file]->extracted->surface();
}

/// `__load` of Python, which each class has by another name: `_Till__load`.
bool is_mangled(std::string_view name) {
    return name.starts_with("__") && !name.ends_with("__") &&
           name.find_first_not_of('_') != std::string_view::npos;
}

/// How code outside of class `type` writes what that calls `name`. That itself of a name that is
/// not mangled, and of a class that is called by underscores alone, which mangles none.
std::string mangled(std::string_view type, std::string_view name) {
    type.remove_prefix(std::min(type.find_first_not_of('_'), type.size()));
    return is_mangled(name) && !type.empty() ? "_" + std::string(type) + std::string(name)
                                             : std::string(name);
}

/// Those of `places` that `is_one` says it of, for a reader.
template <class IsOne>
std::vector<NameUse> uses_where(const IndexSnapshot& snap, std::span<const SitePlace> places,
                                std::size_t length, const NameScan& scan, const IsOne& is_one) {
    std::vector<NameUse> out;
    std::map<std::uint32_t, FileText> texts;
    for (const SitePlace& place : places) {
        if (!snap.files()[place.file]->is_config() && is_one(place)) {
            const auto& text =
                texts.try_emplace(place.file, scan, snap.files()[place.file]->path).first->second;
            const auto at = std::min<std::size_t>(place.begin, text.view().size());
            out.push_back(use_at(place.file, text.view(), static_cast<std::uint32_t>(at), length));
        }
    }
    return out;
}

/// What extraction says of a definition by another name.
struct Renamed {
    analysis::extract::Modifiers modifiers = 0;
    Visibility visibility = Visibility::unspecified;
};

/// Of `row` once it is called `name` where it stands. Nothing where its file is no longer what was
/// indexed or what an editor shows, or takes too long, or where no definition is read there by that
/// name: then the text does not parse, which who writes it tells (edit/definition_guard.hpp).
std::optional<Renamed> renamed(const IndexSnapshot& snap, Row row, std::string_view name,
                               const NameScan& scan) {
    const auto& record = *snap.files()[snap.row_file(row)];
    const FileNow held(snap, scan, snap.row_file(row));
    const auto* language = snap.languages().find(record.language());
    const auto def = held.surface() == nullptr ? kNone : held.def_of(row);
    if (language == nullptr || !record.extracted->failure.empty() || def == kNone) {
        return std::nullopt;
    }
    const auto text = held.text();
    const auto old = snap.symbols().name(row);
    const auto at = identifier_in(text, held.surface()->defs.name_range[def].bytes, old);
    if (text.substr(at.begin, at.end - at.begin) != old) {
        return std::nullopt;
    }
    std::string changed(text.substr(0, at.begin));
    changed.append(name).append(text.substr(at.end));
    const analysis::parse::TimeLimit limit(kNamesTime);
    const auto read =
        analysis::extract::extract_file_facts(*language, changed,
                                              {.registry = &snap.languages(),
                                               .stop = scan.stop,
                                               .scratch = std::pmr::get_default_resource(),
                                               .skip = {}});
    if (!read || read.value().unparsed || limit.over()) {
        return std::nullopt;
    }
    const FileFacts& facts = read.value();
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const auto& own = facts.defs.name_range[d].bytes;
        if (own.begin <= at.begin && at.begin < own.end && facts.str(facts.defs.name[d]) == name) {
            return Renamed{facts.defs.modifiers[d], facts.defs.visibility[d]};
        }
    }
    return std::nullopt;
}

/// Go, Dart: the first letter says who sees it, and somebody else uses it.
std::optional<NewName> shut_in(const IndexSnapshot& snap, Row row, const Renamed& now,
                               std::span<const SitePlace> places, const NameScan& scan) {
    const auto language = snap.symbols().language(row);
    const auto file = snap.row_file(row);
    const auto was = facts_of(snap, file).defs.visibility[snap.row_def(row)];
    if ((language != "go" && language != "dart") || was == Visibility::private_ ||
        now.visibility != Visibility::private_) {
        return std::nullopt;
    }
    const auto& path = snap.files()[file]->path;
    auto uses = uses_where(
        snap, places, snap.symbols().name(row).size(), scan, [&](const SitePlace& place) {
            const auto& there = snap.files()[place.file]->path;
            return language == "go"
                       ? directory_of(there) != directory_of(path) ||
                             facts_of(snap, place.file).package != facts_of(snap, file).package
                       : there != path;
        });
    if (uses.empty()) {
        return std::nullopt;
    }
    return NewName{.why =
                       language == "go"
                           ? "is seen in its own package alone, for its first letter is no "
                             "capital, and other packages use it"
                           : "is seen in its own library alone, for it begins with `_`, and other "
                             "files use it",
                   .fix = "choose a name that they see",
                   .may_be_meant = language == "dart", // a `part` of it is one library with it
                   .uses = std::move(uses)};
}

/// The name of the class that byte `at` of a file of Python is in, "" for none: of the name of one,
/// that around it.
std::string_view class_around(const FileFacts& facts, std::uint32_t at) {
    const auto& defs = facts.defs;
    auto inner = kNone;
    for (std::uint32_t d = 0; d < defs.size() && defs.range[d].bytes.begin <= at; ++d) {
        inner = at < defs.range[d].bytes.end ? d : inner; // in document order
    }
    for (; inner != kNone; inner = defs.parent[inner]) {
        const auto& name = defs.name_range[inner].bytes;
        if (analysis::extract::names_type(defs.kind[inner]) &&
            (at < name.begin || name.end <= at)) {
            return facts.str(defs.name[inner]);
        }
    }
    return {};
}

/// Python: `__load` in a class is what no other one and no module calls so, and one uses it.
std::optional<NewName> shut_in_a_class(const IndexSnapshot& snap, Row row, std::string_view name,
                                       std::span<const SitePlace> places, const NameScan& scan) {
    const auto& t = snap.symbols();
    if (t.language(row) != "python" || !is_mangled(name)) {
        return std::nullopt;
    }
    const Row type = type_of_member(snap, row);
    const auto own = mangled(type == SymbolTable::kNoRow ? "" : t.name(type), name);
    std::map<std::uint32_t, FileNow> files;
    auto uses = uses_where(snap, places, t.name(row).size(), scan, [&](const SitePlace& place) {
        const auto& now = files.try_emplace(place.file, snap, scan, place.file).first->second;
        const auto* facts = now.surface();
        return facts == nullptr || mangled(class_around(*facts, place.begin), name) != own;
    });
    if (uses.empty()) {
        return std::nullopt;
    }
    return NewName{.why = own == name ? "is another name in every class, `_Till" +
                                            std::string(name) + "`, and one uses it"
                                      : "is `" + own + "` to all but the code of " +
                                            std::string(t.name(type)) + ", and it is used outside",
                   .fix = "choose a name that they see",
                   .uses = std::move(uses)};
}

/// Python: the names that `row` changes for all but the code of its class, `_Till__load`: its own,
/// or where it is the class those of all that this has. None that stays what it is.
std::set<std::string> long_names(const IndexSnapshot& snap, Row row, std::string_view name) {
    const auto& t = snap.symbols();
    std::set<std::string> out;
    const auto add = [&](std::string_view type, Row member) {
        const auto written = mangled(type, t.name(member));
        const auto now = member == row ? mangled(type, name) : mangled(name, t.name(member));
        if (written != t.name(member) && written != now) {
            out.insert(written);
        }
    };
    if (const Row type = type_of_member(snap, row); type != SymbolTable::kNoRow) {
        add(t.name(type), row);
    }
    if (analysis::graph::names_type(t.kind[row])) {
        for (const Row member : snap.rows_of_file(snap.row_file(row))) {
            if (t.parent[member] == row) {
                add(t.name(row), member);
            }
        }
    }
    return out;
}

/// Who writes one of those, which is no use that a rename writes.
std::optional<NewName> left_by_long_name(const IndexSnapshot& snap, Row row, std::string_view name,
                                         const NameScan& scan) {
    const auto& t = snap.symbols();
    const auto written =
        t.language(row) == "python" ? long_names(snap, row, name) : std::set<std::string>{};
    std::vector<NameUse> uses;
    std::string first; // that is used
    for (std::uint32_t file = 0; !written.empty() && file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (record.is_config() || record.language() != "python") {
            continue;
        }
        const auto& words = record.extracted->beside().words;
        std::optional<FileText> held;
        for (const auto& each : written) {
            if (!analysis::extract::may_have(words, each)) {
                continue;
            }
            const auto text = (held ? *held : held.emplace(scan, record.path)).view();
            for (auto at = text.find(each); at != std::string_view::npos;
                 at = text.find(each, at + 1)) {
                if (whole_word(text, at, at + each.size())) {
                    first = first.empty() ? each : first;
                    uses.push_back(use_at(file, text, static_cast<std::uint32_t>(at), each.size()));
                }
            }
        }
    }
    if (uses.empty()) {
        return std::nullopt;
    }
    return NewName{.why = "is not what `" + first +
                          "` means, by which the old name is used from "
                          "outside of its class, and which no rename writes",
                   .fix = "edit those lines in the same change",
                   .may_be_meant = true,
                   .uses = std::move(uses)};
}

/// Whether reference `ref` of an attribute stands at one of `places`, sorted.
bool stands_at(std::span<const SitePlace> places, std::uint32_t file, const FileFacts& facts,
               std::uint32_t ref) {
    const auto place = [](const SitePlace& each) { return std::pair(each.file, each.begin); };
    return std::ranges::binary_search(places, std::pair(file, facts.refs.range[ref].bytes.begin),
                                      {}, place);
}

/// C#: `[Trace]` where one attribute is called `Trace` and another `TraceAttribute`. The compiler
/// takes neither, whether that stood there or is written there now.
std::optional<NewName> either_attribute(const IndexSnapshot& snap, Row row, std::string_view name,
                                        const analysis::extract::ExtractionRules& rules,
                                        std::span<const SitePlace> places, const NameScan& scan) {
    const auto& t = snap.symbols();
    if (rules.attribute_suffix.empty() || !analysis::graph::names_type(t.kind[row])) {
        return std::nullopt;
    }
    const std::string brief(shortened(rules, name));
    const bool whole = brief.size() == name.size();
    const std::string rival = whole ? brief + rules.attribute_suffix : brief;
    std::vector<SitePlace> rivals;
    for (const Row each : snap.exact(rival)) {
        if (t.live(each) && t.name(each) == rival && t.language(each) == t.language(row) &&
            analysis::graph::names_type(t.kind[each]) &&
            t.qualified_name(each) != t.qualified_name(row)) { // `partial`, and renamed with it
            const auto file = snap.row_file(each);
            const auto& name_range = facts_of(snap, file).defs.name_range[snap.row_def(each)];
            rivals.push_back({file, name_range.bytes.begin});
        }
    }
    if (rivals.empty()) {
        return std::nullopt;
    }
    std::vector<SitePlace> named(places.begin(), places.end());
    std::ranges::sort(named, {}, [](const SitePlace& p) { return std::pair(p.file, p.begin); });
    std::size_t own = short_sites(snap, snap.row_node(row)).size(); // where the type is one
    std::size_t others = 0;                                         // that write the short name now
    for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
        const auto& record = *snap.files()[file];
        if (record.is_config() || record.language() != t.language(row)) {
            continue;
        }
        const auto& words = record.extracted->beside().words;
        if (!analysis::extract::may_have(words, brief) &&
            !analysis::extract::may_have(words, t.name(row))) {
            continue;
        }
        const FileFacts& facts = record.extracted->facts();
        for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
            if (facts.refs.context[r] == analysis::extract::RefContext::decorate) {
                others += facts.written(r) == brief ? 1U : 0U;
                own += stands_at(named, file, facts, r) ? 1U : 0U;
            }
        }
    }
    if (own == 0 && short_name(snap, row).empty()) {
        return std::nullopt; // no attribute, which `[Trace]` cannot mean
    }
    const auto either = others + (whole ? own : 0);
    if (either == 0) {
        return std::nullopt;
    }
    return NewName{.why = "is an attribute that `[" + brief + "]` names, as `" + rival +
                          "` is: where both are in sight the compiler takes neither, and " +
                          core::counted(either, "place") + " would say it",
                   .fix = std::string(kAnother),
                   .may_be_meant = true,
                   .uses = uses_where(snap, rivals, rival.size(), scan,
                                      [](const SitePlace&) { return true; })};
}

} // namespace

std::vector<NewName> new_name(const IndexSnapshot& snap, Row row, std::string_view name,
                              std::span<const SitePlace> places, const NameScan& scan) {
    std::vector<NewName> out;
    const auto& t = snap.symbols();
    const auto* language = snap.languages().find(t.language(row));
    if (language == nullptr || snap.files()[snap.row_file(row)]->is_config()) {
        return out;
    }
    const auto& defs = facts_of(snap, snap.row_file(row)).defs;
    const auto kind = defs.kind[snap.row_def(row)];
    const auto modifiers = defs.modifiers[snap.row_def(row)];
    if (is_reserved(*language, name, kind)) {
        out.push_back({.why = "is a word of the language itself, and nothing is called so there",
                       .fix = std::string(kAnother)});
        return out;
    }
    const Row type = type_of_member(snap, row);
    if (type != SymbolTable::kNoRow && analysis::extract::callable(kind) &&
        (modifiers & modifier::static_) == 0 && language->constructs(name, t.name(type)) &&
        has_constructors(t.language(type),
                         facts_of(snap, snap.row_file(type)).defs.kind[snap.row_def(type)])) {
        out.push_back({.why = "is the language's name for the constructor of " +
                              std::string(t.name(type)) + ", which no call of a method runs",
                       .fix = std::string(kAnother)});
        return out;
    }
    if (auto shut = shut_in_a_class(snap, row, name, places, scan)) {
        out.push_back(std::move(*shut));
        return out;
    }
    // A module of Elixir is called by the names around it too.
    const bool module = t.language(row) == "elixir" && analysis::extract::owns_members(kind);
    const auto now = module ? std::nullopt : renamed(snap, row, name, scan);
    if (auto shut = now ? shut_in(snap, row, *now, places, scan) : std::nullopt) {
        out.push_back(std::move(*shut));
        if (!out.back().may_be_meant) {
            return out;
        }
    }
    if (const auto contract = contract_of(snap, row, name);
        !contract.empty() && contract != contract_of(snap, row)) {
        out.push_back({.why = "is what `" + std::string(contract) +
                              "` calls a method: code that does not write the name runs it",
                       .fix = std::string(kAnother),
                       .may_be_meant = true});
    } else if (now && (now->modifiers & modifier::implicit) != 0 &&
               (modifiers & modifier::implicit) == 0) {
        out.push_back({.why = "is run by code that does not write its name (as `a == b` does, or "
                              "what starts a program)",
                       .fix = std::string(kAnother),
                       .may_be_meant = true});
    }
    if (auto left = left_by_long_name(snap, row, name, scan)) {
        out.push_back(std::move(*left));
    }
    if (auto either = either_attribute(snap, row, name, language->rules(), places, scan)) {
        out.push_back(std::move(*either));
    }
    return out;
}

} // namespace ulsp::indexer
