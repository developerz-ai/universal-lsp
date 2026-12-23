// What each listed reference of a symbol means, read in the text
// (index/name_verdict.hpp judges, as it does an occurrence no edge covers).
#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"
#include "engine/index/name_uses.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace ulsp::indexer {
namespace {

/// The scopes of a file, definitions or its top level, that write `name` in more than one
/// way (`load`, `json.load`): their edge does not say which of them it is for.
std::set<std::uint32_t> written_apart(const analysis::extract::FileFacts& facts,
                                      std::string_view name) {
    const auto& refs = facts.refs;
    std::map<std::uint32_t, std::string_view> first; // the receiver, by scope
    std::set<std::uint32_t> apart;
    for (std::uint32_t i = 0; i < refs.size(); ++i) {
        if (refs.keyword_owner(i) != nullptr ||
            refs.context[i] == analysis::extract::RefContext::import ||
            facts.str(refs.name[i]) != name) {
            continue;
        }
        const auto receiver = facts.str(refs.receiver[i]);
        if (first.try_emplace(refs.enclosing[i], receiver).first->second != receiver) {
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

/// `visit(subject, names, i)` for every place in a file that is there, file by file;
/// `skip(i)` for those in the files `scan.expired` leaves unread.
template <class Visit, class Skip>
void each_file(const IndexSnapshot& snap, std::uint32_t node, std::span<const SitePlace> places,
               const NameScan& scan, Visit visit, Skip skip) {
    if (snap.graph().ref(node).row == kNoIndex || places.empty()) {
        return;
    }
    NamesakeLists lists;
    SymbolParts parts(snap, scan);
    const NameSubject subject(snap, node, lists, parts);
    std::map<std::uint32_t, std::vector<std::size_t>> by_file;
    for (std::size_t i = 0; i < places.size(); ++i) {
        by_file[places[i].file].push_back(i);
    }
    WorkspaceWords workspace(snap, scan.root, speech(subject.language));
    for (const auto& [file, members] : by_file) {
        if (scan.expired && scan.expired()) {
            std::ranges::for_each(members, skip);
            continue;
        }
        const FileText text(scan, snap.files()[file]->path);
        if (!text.present()) {
            continue;
        }
        analysis::parse::TimeLimit limit(kNamesTime);
        Names names(snap, file, text.view(), workspace, scan);
        for (const auto i : members) {
            visit(subject, names, i);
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

std::vector<SiteMeaning> site_meanings(const IndexSnapshot& snap, std::uint32_t node,
                                       std::span<const SitePlace> places, const NameScan& scan) {
    std::vector<SiteMeaning> out(places.size(), SiteMeaning::listed);
    each_file(
        snap, node, places, scan,
        [&](const NameSubject& subject, Names& names, auto i) {
            auto& file = names.file();
            out[i] = file.in_time(SiteMeaning::open, [&] {
                return file.meaning(subject, places[i].begin, places[i].certain);
            });
        },
        [&](auto i) { out[i] = SiteMeaning::open; });
    return out;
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
        snap, node, places, scan,
        [&](const NameSubject& subject, Names& names, auto i) {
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
        unread);
    return out;
}

std::vector<ReferenceSite> settled_sites(const IndexSnapshot& snap, std::uint32_t node,
                                         const NameScan& scan, bool guesses) {
    std::vector<ReferenceSite> sites = reference_sites(snap, node);
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex) {
        return sites;
    }
    const std::string name(snap.symbols().name(row));
    WorkspaceWords words(snap, scan.root, snap.symbols().language(row));
    std::vector<SitePlace> places;
    std::vector<std::size_t> placed; // index into `sites`
    for (std::size_t i = 0; i < sites.size();) {
        const std::uint32_t file = sites[i].file;
        std::optional<FileText> text; // read for the first site in doubt
        const bool shadowed = brought_from_outside(snap, file, name, words);
        const auto apart = written_apart(snap.files()[file]->extracted->facts(), name);
        for (; i < sites.size() && sites[i].file == file; ++i) {
            ReferenceSite& site = sites[i];
            if ((site.import && !shadowed) || (!site.certain && !guesses)) {
                continue;
            }
            const NodeRef& source = snap.graph().ref(site.source);
            const auto scope =
                source.row == kNoIndex ? analysis::extract::kNone : snap.row_def(source.row);
            if (site.certain && !apart.contains(scope) && !shadowed) {
                continue;
            }
            if (!text) {
                text.emplace(scan, snap.files()[file]->path);
            }
            if (!text->present() || core::hash128(text->view()) != snap.files()[file]->content) {
                continue;
            }
            const auto at = identifier_in(text->view(), {site.begin, site.end}, name);
            places.push_back({file, at.begin, site.certain});
            placed.push_back(i);
        }
    }
    const auto meanings = site_meanings(snap, node, places, scan);
    std::vector<ReferenceSite> out;
    for (std::size_t i = 0, k = 0; i < sites.size(); ++i) {
        const auto meaning =
            k < placed.size() && placed[k] == i ? meanings[k++] : SiteMeaning::listed;
        if (meaning == SiteMeaning::other) {
            continue;
        }
        if (meaning != SiteMeaning::listed) {
            sites[i].certain = meaning == SiteMeaning::subject;
        }
        out.push_back(sites[i]);
    }
    return out;
}

} // namespace ulsp::indexer
