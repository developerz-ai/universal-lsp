// What each listed reference of a symbol means, read in the text
// (index/name_verdict.hpp judges, as it does an occurrence no edge covers).
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/python_names.hpp"
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_refs.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::indexer {
namespace {

/// Where a file's code writes `name` alone: `load`, and not `json.load`.
std::set<std::uint32_t> bare_uses(const analysis::extract::FileFacts& facts,
                                  std::string_view name) {
    const auto& refs = facts.refs;
    std::set<std::uint32_t> out;
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.receiver[i].length == 0 && facts.str(refs.name[i]) == name &&
            refs.context[i] != analysis::extract::RefContext::import &&
            refs.keyword_owner(i) == nullptr) {
            out.insert(refs.range[i].bytes.begin);
        }
    }
    return out;
}

/// One file's text, and its names once a place needs them.
class Names {
public:
    Names(const IndexSnapshot& snap, std::uint32_t file, std::string_view text,
          WorkspaceWords& words, const NameScan& scan)
        : snap_(snap), file_(file), text_(text), words_(words), scan_(scan) {}

    std::string_view text() const noexcept { return text_; }

    FileNames& file() {
        if (!names_) {
            names_.emplace(snap_, file_, text_, words_, scan_.stop);
        }
        return *names_;
    }

private:
    const IndexSnapshot& snap_;
    std::uint32_t file_;
    std::string_view text_;
    WorkspaceWords& words_;
    const NameScan& scan_;
    std::optional<FileNames> names_;
};

/// `visit(subject, names, a, i)` for every place `i` of `asked[a]` in a file that is there,
/// file by file: one that several symbols are asked about in is read once. `skip(a, i)` for
/// those in the files `scan.expired` leaves unread.
template <class Visit, class Skip>
void each_file(const IndexSnapshot& snap, std::span<const SymbolPlaces> asked, const NameScan& scan,
               Visit visit, Skip skip) {
    NamesakeLists lists;
    SymbolParts parts(snap, scan);
    std::vector<std::optional<NameSubject>> subjects(asked.size());
    std::map<std::uint32_t, std::vector<std::pair<std::size_t, std::size_t>>> by_file;
    std::map<std::string_view, WorkspaceWords> words; // of the languages that go together
    for (std::size_t a = 0; a < asked.size(); ++a) {
        if (snap.graph().ref(asked[a].node).row == kNoIndex || asked[a].places.empty()) {
            continue;
        }
        subjects[a].emplace(snap, asked[a].node, lists, parts);
        const auto group = speech(subjects[a]->language);
        words.try_emplace(group, snap, scan.root, group);
        for (std::size_t i = 0; i < asked[a].places.size(); ++i) {
            by_file[asked[a].places[i].file].emplace_back(a, i);
        }
    }
    for (const auto& [file, members] : by_file) {
        if (scan.expired && scan.expired()) {
            for (const auto& [a, i] : members) {
                skip(a, i);
            }
            continue;
        }
        const FileText text(scan, snap.files()[file]->path);
        if (!text.present()) {
            continue;
        }
        analysis::parse::TimeLimit limit(kNamesTime);
        auto& own = words.at(speech(subjects[members.front().first]->language));
        Names names(snap, file, text.view(), own, scan);
        for (const auto& [a, i] : members) {
            visit(*subjects[a], names, a, i);
        }
    }
}

/// Only what stands alone between a brace or comma and the next is a shorthand.
bool may_be_shorthand(std::string_view text, std::uint32_t begin, std::size_t length) {
    constexpr std::string_view space = " \t\r\n";
    const auto before =
        begin == 0 ? std::string_view::npos : text.find_last_not_of(space, begin - 1);
    const auto after = text.find_first_not_of(space, begin + length);
    return before != std::string_view::npos && after != std::string_view::npos &&
           (text[before] == '{' || text[before] == ',') &&
           (text[after] == '}' || text[after] == ',' || text[after] == '=');
}

/// Whether some import of the file brings `name` in from outside the workspace.
bool brought_from_outside(const IndexSnapshot& snap, std::uint32_t file, std::string_view name,
                          WorkspaceWords& words) {
    const auto& record = *snap.files()[file];
    if (record.is_config()) {
        return false;
    }
    const auto& facts = record.extracted->facts();
    const auto& imports = facts.imports;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto bound =
            std::span(imports.bound_names).subspan(imports.first_bound[i], imports.bound_count[i]);
        if (std::ranges::any_of(bound, [&](auto b) { return facts.str(b) == name; }) &&
            words.outside(facts.str(imports.spec[i]), record.language()) &&
            !words.lacks(record.path, facts, facts.str(imports.spec[i]))) {
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<std::vector<SiteMeaning>> site_meanings(const IndexSnapshot& snap,
                                                    std::span<const SymbolPlaces> asked,
                                                    const NameScan& scan) {
    std::vector<std::vector<SiteMeaning>> out;
    for (const SymbolPlaces& each : asked) {
        out.emplace_back(each.places.size(), SiteMeaning::listed);
    }
    ParseBudget budget(scan.most_parsed);
    each_file(
        snap, asked, scan,
        [&](const NameSubject& subject, Names& names, auto a, auto i) {
            auto& file = names.file();
            const SitePlace& place = asked[a].places[i];
            out[a][i] = file.in_time(SiteMeaning::open, [&] {
                return file.meaning(subject, place.begin, place.certain, budget)
                    .value_or(SiteMeaning::unread);
            });
        },
        [&](auto a, auto i) { out[a][i] = SiteMeaning::open; });
    return out;
}

std::vector<SiteMeaning> site_meanings(const IndexSnapshot& snap, std::uint32_t node,
                                       std::span<const SitePlace> places, const NameScan& scan) {
    return std::move(site_meanings(snap, std::array{SymbolPlaces{node, places}}, scan).front());
}

std::vector<std::string> renamed_spellings(const IndexSnapshot& snap, std::uint32_t node,
                                           std::span<const SitePlace> places,
                                           const std::string& new_name, const NameScan& scan) {
    std::vector<std::string> out(places.size(), new_name);
    // What is not known is not written: the wrong one of the two changes the program.
    const auto unread = [&](std::size_t i) {
        throw core::BudgetExceeded("indexer::renamed_spellings",
                                   "'" + snap.files()[places[i].file]->path +
                                       "' could not be read in time to tell how it spells '" +
                                       new_name + "'",
                                   "nothing was written; ask again, or leave that file out "
                                   "(keep) and rename there by hand");
    };
    each_file(
        snap, std::array{SymbolPlaces{node, places}}, scan,
        [&](const NameSubject& subject, Names& names, auto /*a*/, auto i) {
            if (!may_be_shorthand(names.text(), places[i].begin, subject.name.size())) {
                return;
            }
            auto& file = names.file();
            out[i] = file.in_time(std::string{},
                                  [&] { return file.renamed(subject, places[i].begin, new_name); });
            if (out[i].empty()) {
                unread(i);
            }
        },
        [&](auto /*a*/, auto i) { unread(i); });
    return out;
}

namespace {

/// Whether a file of the index gives `name` to something that is called otherwise there.
bool given_anew(const IndexSnapshot& snap, std::string_view language, std::string_view name) {
    const bool rust = language == "rust";
    return std::ranges::any_of(snap.files(), [&](const RecordPtr& record) {
        if (record->is_config() ||
            !(rust ? record->language() == "rust" : is_script(record->language())) ||
            !analysis::extract::may_have(record->extracted->beside().words, name)) {
            return false;
        }
        const auto& facts = record->extracted->surface();
        const auto& imports = facts.imports;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            for (std::uint32_t k = 0; k < imports.bound_count[i]; ++k) {
                const auto at = imports.first_bound[i] + k;
                if (facts.str(imports.bound_names[at]) == name &&
                    gives_another(rust ? taken_from(facts.str(imports.spec[i]), name)
                                       : exported_item(facts, i, at),
                                  name)) {
                    return true;
                }
            }
        }
        const auto& aliases = *facts.namespace_aliases;
        for (std::uint32_t a = 0; a < aliases.size(); ++a) {
            if (facts.str(aliases.name[a]) == name &&
                gives_another(facts.str(aliases.target[a]), name)) {
                return true;
            }
        }
        return false;
    });
}

} // namespace

std::vector<bool> by_another_name(const IndexSnapshot& snap, std::uint32_t node,
                                  std::span<const ReferenceSite> sites, const NameScan& scan) {
    std::vector<bool> out(sites.size());
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex || sites.empty()) {
        return out;
    }
    const auto& t = snap.symbols();
    const auto language = t.language(row);
    if ((!is_script(language) && language != "rust") ||
        t.kind[row] == analysis::graph::NodeKind::method ||
        t.kind[row] == analysis::graph::NodeKind::field || // which no module gives a name
        !given_anew(snap, language, t.name(row))) {
        return out;
    }
    std::vector<SitePlace> places;
    places.reserve(sites.size());
    std::ranges::transform(sites, std::back_inserter(places), [](const ReferenceSite& site) {
        return SitePlace{site.file, site.begin, site.certain};
    });
    const auto unread = [&](std::size_t i) {
        if (sites[i].certain) { // else nobody writes it
            throw core::BudgetExceeded("indexer::by_another_name",
                                       "'" + snap.files()[sites[i].file]->path +
                                           "' could not be read in time to tell whether '" +
                                           std::string(t.name(row)) + "' is another name there",
                                       "nothing was written; ask again");
        }
    };
    each_file(
        snap, std::array{SymbolPlaces{node, places}}, scan,
        [&](const NameSubject& subject, Names& names, auto /*a*/, auto i) {
            auto& file = names.file();
            const auto at =
                identifier_in(names.text(), {sites[i].begin, sites[i].end}, subject.name).begin;
            const auto said = file.in_time(std::optional<bool>{}, [&] {
                return std::optional(file.by_another_name(subject, at));
            });
            if (!said) {
                unread(i);
            }
            out[i] = said.value_or(false);
        },
        [&](auto /*a*/, auto i) { unread(i); });
    return out;
}

namespace {

/// Which import statement of a file takes a symbol for certain, as far as the index says it: what
/// any other of its name takes is read in the text (FileNames::listed_import).
class ProvenImports {
public:
    using Span = analysis::extract::Span;

    ProvenImports(const IndexSnapshot& snap, std::uint32_t node, std::string_view name)
        : snap_(snap), name_(name), own_(snap.graph().entity(node)) {
        const auto& t = snap.symbols();
        const auto subject = snap.graph().ref(node).row;
        const auto group = speech(t.language(subject));
        member_ = t.kind[subject] == analysis::graph::NodeKind::method ||
                  t.kind[subject] == analysis::graph::NodeKind::field;
        namesakes_ = std::ranges::any_of(snap.exact(name), [&](analysis::index::Row row) {
            return t.name(row) == name && speech(t.language(row)) == group && !own(row);
        });
    }

    /// `here`: the sites of the file.
    std::optional<Span> in(std::uint32_t file, std::span<const ReferenceSite> here) {
        const auto& facts = snap_.files()[file]->extracted->facts();
        const auto language = snap_.files()[file]->language();
        if (says_whole_names(language)) {
            return by_whole_name(facts, language);
        }
        // Elsewhere a statement may bring two of a name, a type and a function.
        return namesakes_ && !files_are_modules(language) ? std::nullopt : by_a_use(facts, here);
    }

private:
    bool own(analysis::index::Row row) const {
        return std::ranges::find(own_, snap_.row_node(row)) != own_.end();
    }

    /// `alias Shop.Till` below `alias My.Shop`: of My.Shop.
    static bool aliased(const analysis::extract::FileFacts& facts, std::string_view spec) {
        const auto first = spec.substr(0, spec.find('.'));
        return std::ranges::any_of(facts.imports.bound_names, [&](auto name) {
            return first != spec && facts.str(name) == first;
        });
    }

    std::optional<Span> by_whole_name(const analysis::extract::FileFacts& facts,
                                      std::string_view language) {
        for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
            const auto spec = facts.str(facts.imports.spec[i]);
            if (!spec.ends_with(name_) || (language == "elixir" && aliased(facts, spec))) {
                continue;
            }
            const auto [known, fresh] = whole_.try_emplace(std::string(spec));
            if (fresh) {
                const auto rows = named_whole(snap_, name_, language, spec);
                known->second =
                    !rows.empty() && std::ranges::all_of(rows, [&](auto row) { return own(row); });
            }
            if (known->second) {
                return facts.imports.range[i].bytes;
            }
        }
        return std::nullopt;
    }

    /// The one statement that binds the name, where code that writes the bare name is proven to
    /// mean the symbol.
    std::optional<Span> by_a_use(const analysis::extract::FileFacts& facts,
                                 std::span<const ReferenceSite> here) const {
        // A bare name may be what the file declares, a member has from its object, or an `import *`
        // below the statement binds.
        if (member_ || analysis::extract::bound_by_others_too(facts, name_) ||
            std::ranges::any_of(facts.defs.name, [&](analysis::extract::StrRef name) {
                return facts.str(name) == name_;
            })) {
            return std::nullopt;
        }
        const auto& imports = facts.imports;
        std::optional<Span> statement;
        Span visible;
        for (std::uint32_t i = 0; i < imports.size(); ++i) {
            for (std::uint32_t k = 0; imports.reexport[i] == 0 && k < imports.bound_count[i]; ++k) {
                const auto at = imports.first_bound[i] + k;
                if (facts.str(imports.bound_names[at]) != name_) {
                    continue;
                }
                if (statement) {
                    return std::nullopt; // `try: from fast import run`, `except ImportError: ...`
                }
                statement = imports.range[i].bytes;
                visible = imports.bound_visible[at];
            }
        }
        const auto bare = statement ? bare_uses(facts, name_) : std::set<std::uint32_t>{};
        const bool proven = std::ranges::any_of(here, [&](const ReferenceSite& site) {
            return site.certain && bare.contains(site.begin) &&
                   (visible.empty() || (visible.begin <= site.begin && site.begin < visible.end));
        });
        return proven ? statement : std::nullopt;
    }

    const IndexSnapshot& snap_;
    std::string_view name_;
    std::vector<std::uint32_t> own_;
    bool namesakes_ = false;
    bool member_ = false;
    std::map<std::string, bool, std::less<>> whole_; // by what imports say
};

/// The sites of a symbol of which the index does not say what they mean.
struct InDoubt {
    std::vector<SitePlace> places;
    std::vector<std::size_t> at; // each one's index among the sites
};

/// Marks the imports among `sites` that are proven to take the symbol: the site of one is else as
/// unsure as the least sure use in its file, whatever that means.
InDoubt in_doubt(const IndexSnapshot& snap, std::uint32_t node, std::vector<ReferenceSite>& sites,
                 const NameScan& scan, bool guesses) {
    InDoubt out;
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex || sites.empty()) {
        return out;
    }
    const std::string name(snap.symbols().name(row));
    ProvenImports imports(snap, node, name);
    WorkspaceWords words(snap, scan.root, snap.symbols().language(row));
    // A rename asks: does the call have the labels of the method that the edge goes to?
    const bool labelled = guesses && std::ranges::any_of(snap.exact(name), [&](auto other) {
                              return told_by_labels(snap, row, other);
                          });
    for (std::size_t i = 0; i < sites.size();) {
        const std::uint32_t file = sites[i].file;
        std::optional<FileText> text; // read for the first site in doubt
        const bool shadowed = brought_from_outside(snap, file, name, words);
        const auto& facts = snap.files()[file]->extracted->facts();
        const auto brought =
            imports.in(file, std::ranges::equal_range(sites, file, {}, &ReferenceSite::file));
        // One place of a scope may stand above an `import *` that another is below.
        const bool again = analysis::extract::bound_by_others_too(facts, name);
        for (; i < sites.size() && sites[i].file == file; ++i) {
            ReferenceSite& site = sites[i];
            // The file uses the symbol, and may take another of its name all the same: `import a`
            // and `from b import Till`.
            const bool taken = site.import && !(brought && brought->begin <= site.begin &&
                                                site.begin < brought->end);
            if (site.import && !shadowed && !taken) {
                site.certain = true;
                continue;
            }
            if (site.certain ? !shadowed && !taken && !again && !labelled
                             : !site.shared && !guesses) {
                continue;
            }
            if (!text) {
                text.emplace(scan, snap.files()[file]->path);
            }
            if (!text->present() || core::hash128(text->view()) != snap.files()[file]->content) {
                continue;
            }
            const auto at = identifier_in(text->view(), {site.begin, site.end}, name);
            out.places.push_back({file, at.begin, site.certain});
            out.at.push_back(i);
        }
    }
    return out;
}

} // namespace

std::vector<std::vector<ReferenceSite>> settled_sites(const IndexSnapshot& snap,
                                                      std::span<const std::uint32_t> nodes,
                                                      const NameScan& scan, bool guesses,
                                                      std::span<const SymbolNodes> together) {
    std::vector<std::vector<ReferenceSite>> out;
    std::vector<InDoubt> doubts;
    std::vector<SymbolPlaces> asked;
    FileRefs read(snap);
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        out.push_back(
            reference_sites(snap, nodes[n], together.empty() ? SymbolNodes{} : together[n], &read));
        doubts.push_back(in_doubt(snap, nodes[n], out.back(), scan, guesses));
    }
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        asked.push_back({nodes[n], doubts[n].places});
    }
    const auto meanings = site_meanings(snap, asked, scan);
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        std::vector<ReferenceSite> kept;
        std::size_t k = 0;
        for (std::size_t i = 0; i < out[n].size(); ++i) {
            const auto meaning = k < doubts[n].at.size() && doubts[n].at[k] == i
                                     ? meanings[n][k++]
                                     : SiteMeaning::listed;
            if (meaning == SiteMeaning::other) {
                continue;
            }
            kept.push_back(std::move(out[n][i]));
            if (meaning != SiteMeaning::listed) {
                kept.back().certain = meaning == SiteMeaning::subject;
                kept.back().unread = meaning == SiteMeaning::unread;
            }
        }
        out[n] = std::move(kept);
    }
    return out;
}

std::vector<ReferenceSite> settled_sites(const IndexSnapshot& snap, std::uint32_t node,
                                         const NameScan& scan, bool guesses) {
    return std::move(settled_sites(snap, std::array{node}, scan, guesses).front());
}

} // namespace ulsp::indexer
