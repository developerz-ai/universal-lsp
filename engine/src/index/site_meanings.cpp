// What each listed reference of a symbol means, read in the text
// (index/name_verdict.hpp judges, as it does an occurrence no edge covers).
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/name_uses.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <utility>

namespace ulsp::indexer {
namespace {

/// The scopes of a file, definitions or its top level, that write `name` in more than one
/// way (`load`, `json.load`): their edge does not say which of them it is for.
std::set<std::uint32_t> written_apart(const analysis::extract::FileFacts& facts,
                                      std::string_view name, bool crowded) {
    const auto& refs = facts.refs;
    std::map<std::uint32_t, WrittenWay> first; // by scope
    std::set<std::uint32_t> apart;
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.keyword_owner(i) != nullptr ||
            refs.context[i] == analysis::extract::RefContext::import ||
            facts.str(refs.name[i]) != name) {
            continue;
        }
        const auto way = written_way(facts, i, crowded);
        if (first.try_emplace(refs.enclosing[i], way).first->second != way) {
            apart.insert(refs.enclosing[i]);
        }
    }
    return apart;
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
            words.outside(facts.str(imports.spec[i]), record.language())) {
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

/// Whether something else than `node` is called `name` in its languages.
bool has_namesakes(const IndexSnapshot& snap, std::uint32_t node, std::string_view name) {
    const auto& t = snap.symbols();
    const auto own = snap.graph().entity(node);
    const auto group = speech(t.language(snap.graph().ref(node).row));
    return std::ranges::any_of(snap.exact(name), [&](analysis::index::Row row) {
        return t.name(row) == name && speech(t.language(row)) == group &&
               std::ranges::find(own, snap.row_node(row)) == own.end();
    });
}

/// Whether the import statement at `begin` may take another than what `declaring` has by the name;
/// `namesakes`: there is another.
bool may_take_another(NamedFiles& named, const analysis::extract::FileFacts& facts,
                      std::uint32_t begin, std::uint32_t declaring, bool namesakes) {
    const auto& imports = facts.imports;
    bool unseen = false;
    for (std::uint32_t i = 0; i < imports.size(); ++i) {
        const auto range = imports.range[i].bytes;
        if (begin < range.begin || begin >= range.end) {
            continue;
        }
        const auto spec = facts.str(imports.spec[i]);
        if (namesakes && named.of(spec) == std::vector{declaring}) {
            return false;
        }
        unseen = unseen || (!namesakes && named.unseen(spec));
    }
    return namesakes || unseen;
}

/// The sites of a symbol whose edge does not say what they mean.
struct InDoubt {
    std::vector<SitePlace> places;
    std::vector<std::size_t> at; // each one's index among the sites
};

InDoubt in_doubt(const IndexSnapshot& snap, std::uint32_t node,
                 const std::vector<ReferenceSite>& sites, const NameScan& scan, bool guesses) {
    InDoubt out;
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex || sites.empty()) {
        return out;
    }
    const std::string name(snap.symbols().name(row));
    const bool crowded = crowded_name(snap, name);
    const bool namesakes = has_namesakes(snap, node, name);
    WorkspaceWords words(snap, scan.root, snap.symbols().language(row));
    for (std::size_t i = 0; i < sites.size();) {
        const std::uint32_t file = sites[i].file;
        std::optional<FileText> text; // read for the first site in doubt
        const bool shadowed = brought_from_outside(snap, file, name, words);
        const auto& facts = snap.files()[file]->extracted->facts();
        const auto apart = written_apart(facts, name, crowded);
        NamedFiles named(snap, file, scan.root);
        for (; i < sites.size() && sites[i].file == file; ++i) {
            const ReferenceSite& site = sites[i];
            // The file uses the symbol, and may take another of its name all the same: `import a`
            // and `from b import Till`.
            const bool taken = site.import && may_take_another(named, facts, site.begin,
                                                               snap.row_file(row), namesakes);
            if ((site.import && !shadowed && !taken) ||
                (!site.certain && !site.shared && !guesses)) {
                continue;
            }
            const NodeRef& source = snap.graph().ref(site.source);
            const auto scope =
                source.row == kNoIndex ? analysis::extract::kNone : snap.row_def(source.row);
            if (site.certain && !apart.contains(scope) && !shadowed && !taken) {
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
    for (std::size_t n = 0; n < nodes.size(); ++n) {
        out.push_back(
            reference_sites(snap, nodes[n], together.empty() ? SymbolNodes{} : together[n]));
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
