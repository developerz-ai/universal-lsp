// The pass over the files: which can spell the names at all, where they do,
// and what each occurrence comes to (index/name_verdict.hpp).
#include "engine/index/name_uses.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/scan_progress.hpp"
#include "index/accessor_uses.hpp"
#include "index/asked_name.hpp"
#include "index/asked_words.hpp"
#include "index/file_text.hpp"
#include "index/files_ahead.hpp"
#include "index/known_words.hpp"
#include "index/name_pages.hpp"
#include "index/name_verdict.hpp"
#include "index/scan_misses.hpp"
#include "index/scanned_files.hpp"
#include "index/text_lines.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>

namespace ulsp::indexer {
namespace {

/// The files that import `file`, by index.
std::set<std::uint32_t> importers(const IndexSnapshot& snap, std::uint32_t file) {
    std::set<std::uint32_t> out;
    for (const QueryEdge& e : snap.graph().in(snap.file_node(file))) {
        const NodeRef& from = snap.graph().ref(e.node);
        if (e.kind == analysis::graph::EdgeKind::imports && from.row == kNoIndex &&
            !snap.files()[from.file]->is_config()) {
            out.insert(from.file);
        }
    }
    return out;
}

/// The languages in which a file can hand out what it declares by a name no other file
/// spells. In every other one the statement that gives it a new name spells the old.
bool hands_out_otherwise(std::string_view group) {
    return group == speech("javascript") || group == speech("lua");
}

/// A script without these words does not: it needs no parse.
bool may_hand_out_otherwise(std::string_view text, std::string_view group) {
    return group == speech("lua") ||
           std::ranges::any_of(
               std::array<std::string_view, 4>{"default", "exports", " as ", "export ="},
               [&](std::string_view word) { return text.find(word) != std::string_view::npos; });
}

/// The languages whose files are read for a name: a style sheet's for a class or an id, even
/// one of a page's own `<style>`.
std::string_view group_of(const NameSubject& subject) {
    return speech(subject.page_name == PageName::none ? std::string_view(subject.language) : "css");
}

/// A symbol, its place among those asked about, and what is told of it.
struct Asking {
    std::size_t symbol = 0;
    const NameSubject* subject = nullptr;
    NameUses* uses = nullptr;
};

/// NameUses::aliases of `asking`, all declared in `file`.
void find_aliases(const IndexSnapshot& snap, const NameScan& scan, WorkspaceWords& workspace,
                  std::uint32_t file, const std::vector<Asking>& asking, ParseBudget& budget,
                  ScanMisses::Files& unread) {
    auto from = importers(snap, file);
    std::erase_if(from, [files = ScannedFiles(snap, scan)](std::uint32_t importer) {
        return !files.has(importer);
    });
    const FileText held(scan, snap.files()[file]->path);
    if (from.empty() || !held.present() ||
        !may_hand_out_otherwise(held.view(), speech(snap.files()[file]->language()))) {
        return;
    }
    if (!budget.take(held.view().size())) {
        unread.left.insert(from.begin(), from.end());
        return;
    }
    std::vector<std::pair<NameUses*, std::vector<std::string>>> exported;
    {
        const analysis::parse::TimeLimit limit(kNamesTime);
        FileNames names(snap, file, held.view(), workspace, scan.stop);
        for (const auto& [symbol, subject, uses] : asking) {
            auto as = names.in_time(std::vector<std::string>{},
                                    [&] { return names.exported_as(*subject); });
            if (!as.empty()) {
                exported.emplace_back(uses, std::move(as));
            }
        }
        if (analysis::parse::TimeLimit::reached()) {
            unread.late.insert(from.begin(), from.end());
            return;
        }
    }
    for (auto at = from.begin(); !exported.empty() && at != from.end(); ++at) {
        if (scan.expired && scan.expired()) {
            unread.late.insert(at, from.end());
            return;
        }
        const std::uint32_t importer = *at;
        const FileText text(scan, snap.files()[importer]->path);
        if (!text.present()) {
            continue;
        }
        if (!budget.take(text.view().size())) {
            unread.left.insert(importer);
            continue;
        }
        const analysis::parse::TimeLimit limit(kNamesTime);
        FileNames names(snap, importer, text.view(), workspace, scan.stop);
        Lines lines(text.view());
        for (const auto& [uses, as] : exported) {
            for (const auto begin : names.in_time(std::vector<std::uint32_t>{},
                                                  [&] { return names.imports_of(file, as); })) {
                if (uses->aliases.size() < scan.limit) {
                    uses->aliases.push_back(lines.use(importer, begin, 0));
                }
            }
        }
        if (analysis::parse::TimeLimit::reached()) {
            unread.late.insert(at, from.end());
            return;
        }
    }
}

} // namespace

std::vector<NameUses> unexplained_uses(const IndexSnapshot& snap,
                                       std::span<const std::uint32_t> nodes, const NameScan& scan) {
    std::vector<NameUses> out(nodes.size());
    // One pass per group of languages that share names, and one over the files of all others for
    // the names they can use bare.
    std::map<Pass, std::vector<std::size_t>> passes;
    std::vector<std::optional<NameSubject>> subjects(nodes.size());
    std::vector<bool> first(nodes.size()); // of the definitions of one symbol
    NamesakeLists lists;
    SymbolParts parts(snap, scan);
    std::set<const void*> families;
    const ScannedFiles files(snap, scan);
    ParseBudget budget(scan.most_parsed);
    ResumedScan resumed(snap, nodes, scan);
    std::map<std::string_view, std::size_t> all; // the files of a group
    const auto files_of = [&](std::string_view group) {
        const auto [it, fresh] = all.try_emplace(group, 0);
        for (std::uint32_t at = 0; fresh && at < files.size(); ++at) {
            it->second += can_spell(snap, files[at], {group}) ? 1U : 0U;
        }
        return it->second;
    };
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto row = snap.graph().ref(nodes[i]).row;
        if (row == kNoIndex) {
            continue;
        }
        through_bases(snap, nodes[i], out[i]);
        if (scan.expired && scan.expired()) {
            out[i].complete = false; // nothing was looked for
            out[i].unread = files_of(speech(snap.symbols().language(row)));
            continue;
        }
        subjects[i].emplace(snap, nodes[i], lists, parts);
        if (subjects[i]->titled) {
            continue;
        }
        first[i] = families.insert(&subjects[i]->parts()).second;
        passes[{group_of(*subjects[i])}].push_back(i);
        if (subjects[i]->abroad) {
            passes[{group_of(*subjects[i]), true}].push_back(i);
        }
    }
    for (auto& [pass, members] : passes) {
        const auto group = pass.group;
        std::erase_if(members, [&](std::size_t i) { return out[i].more; });
        resumed.begin(group);
        std::vector<AskedName> asked;
        std::unordered_map<std::string_view, std::size_t> words;
        const auto want = [&](std::string_view name, std::size_t i) {
            const auto [it, fresh] = words.try_emplace(name, asked.size());
            if (fresh) {
                asked.emplace_back(snap, name);
            }
            asked[it->second].add(i, *subjects[i]);
        };
        for (const auto i : members) {
            want(subjects[i]->name, i);
            if (!pass.abroad && subjects[i]->member) {
                if (const auto* language = snap.languages().find(subjects[i]->language)) {
                    for (const auto& run : language->rules().runs) {
                        if (run.target == subjects[i]->name) {
                            for (const auto& word : run.spellings) {
                                want(word, i);
                            }
                        }
                    }
                }
            }
            if (!subjects[i]->attribute.empty()) {
                want(subjects[i]->attribute, i);
            }
        }
        std::vector<std::string_view> spelled;
        std::ranges::transform(asked, std::back_inserter(spelled), &AskedName::text);
        const AskedWords written(spelled);
        KnownWords known(snap, scan, std::move(spelled));
        const auto may_have_one = [&](std::uint32_t file) {
            return !words_tell(snap, file, pass) || known.may_have_one(file);
        };
        // The path of the one at `at`, where it is read.
        const auto reads = [&](std::uint32_t at) -> const std::string* {
            const auto file = files[at];
            return can_spell(snap, file, pass) && may_have_one(file) ? &snap.files()[file]->path
                                                                     : nullptr;
        };
        std::size_t active = members.size();
        bool stopped = false;
        ScanMisses misses;
        const auto expired = [&] { return stopped = stopped || (scan.expired && scan.expired()); };
        const auto counted = [&](std::size_t i) {
            return out[i].unexplained.size() + (scan.strings_count ? out[i].quoted.size() : 0);
        };
        const auto add = [&](const FoundUse& found) {
            NameUses& uses = out[found.symbol];
            if (uses.more) {
                return; // judged by an earlier scan, which had found less until there
            }
            (uses.*found.list).push_back(found.use);
            if (resumed.counts(found) && counted(found.symbol) == scan.limit) {
                uses.more = true;
                --active;
                resumed.done_with(found.symbol);
            }
        };
        WorkspaceWords workspace(snap, scan.root, group);
        FilesAhead ahead(scan.root);
        std::uint32_t at = 0;
        for (; at < files.size() && active != 0 && !stopped; ++at) {
            const auto file = files[at];
            if (!can_spell(snap, file, pass)) {
                continue;
            }
            if (expired()) {
                misses.late(file);
                continue; // the last round
            }
            if (scan.reading) {
                scan.reading(at + 1U, files.size());
            }
            if (!may_have_one(file)) {
                continue;
            }
            ahead.before(at, files.size(), reads);
            const FileText held(scan, snap.files()[file]->path);
            if (!held.present()) {
                continue; // it names nothing any more
            }
            const std::string_view text = held.view();
            if (const auto judged = resumed.enter(file, text, counted)) {
                std::ranges::for_each(*judged, add);
                continue;
            }
            analysis::parse::TimeLimit limit(kNamesTime);
            Lines lines(text);
            std::optional<FileNames> names; // read only when a word is found
            const bool own = speech(snap.files()[file]->language()) == group;
            const auto* language = snap.languages().find(snap.files()[file]->language());
            const bool registered_words =
                language != nullptr &&
                std::ranges::any_of(language->rules().runs, [&](const auto& rule) {
                    return std::ranges::any_of(rule.spellings, [&](const auto& word) {
                        return text.find(word) != std::string_view::npos;
                    });
                });
            const auto found = [&](std::size_t w, std::uint32_t begin) {
                auto& asking = asked[w].symbols();
                if (asking.empty() || expired() || (scan.settled && scan.settled(file, begin))) {
                    return;
                }
                if (!names) {
                    names.emplace(snap, file, text, workspace, scan.stop);
                }
                const auto length = asked[w].text().size();
                const auto end = begin + static_cast<std::uint32_t>(length);
                const auto written_name = asked[w].text();
                const auto registered_target = language == nullptr
                                                   ? std::string_view{}
                                                   : language->rules().run_target(written_name);
                const bool exact_word =
                    language != nullptr &&
                    (!registered_target.empty() ||
                     std::ranges::any_of(language->rules().runs, [&](const auto& rule) {
                         return rule.target == written_name;
                     }));
                std::optional<NameUse> use; // the same for each of them
                const auto judge = [&](std::size_t i) {
                    const bool attribute = asked[w].text() == subjects[i]->attribute;
                    const bool registered = written_name != subjects[i]->name && !attribute;
                    if (registered ? (!own || registered_target != subjects[i]->name)
                                   : (names->unread() ? attribute
                                                      : names->is_attribute(*subjects[i], begin) !=
                                                            attribute)) {
                        return; // its other name is found there too
                    }
                    const auto told = names->in_time(std::optional(NameVerdict::open), [&] {
                        if (registered) {
                            return std::optional(
                                names->registered(*subjects[i], std::string(written_name), begin));
                        }
                        auto by_facts = names->by_facts(*subjects[i], begin);
                        if (!by_facts && scan.imports_told &&
                            names->told_by_a_use(*subjects[i], begin, end)) {
                            by_facts = NameVerdict::known;
                        }
                        return by_facts || !names->may_ask(begin, budget)
                                   ? by_facts
                                   : names->by_syntax(*subjects[i], begin, end);
                    });
                    if (!told) {
                        misses.left(i, file);
                        return;
                    }
                    std::vector<NameUse> NameUses::*list = nullptr;
                    if (*told == NameVerdict::open) {
                        list = &NameUses::unexplained;
                    } else if (*told == NameVerdict::quoted && out[i].quoted.size() < scan.limit) {
                        list = &NameUses::quoted;
                    } else if (*told == NameVerdict::along && first[i]) {
                        list = &NameUses::along;
                    } else if (*told == NameVerdict::again && scan.again) {
                        list = &NameUses::again;
                    } else if (*told == NameVerdict::taken) {
                        list = &NameUses::taken;
                    }
                    if (list != nullptr) {
                        use = use ? use : lines.use(file, begin, length);
                        const FoundUse place{i, list, *use};
                        resumed.found(place);
                        add(place);
                    }
                };
                // Ordinary spellings can use graph proofs when the file writes no registered
                // spelling whose edge could be mistaken for that literal spelling.
                const bool literal_proof = registered_target.empty() && !registered_words;
                const auto proven =
                    own && (!exact_word || literal_proof)
                        ? names->in_time(std::optional<ProvenPlace>{},
                                         [&] { return names->proven(asked[w], begin); })
                        : std::nullopt;
                if (const auto few = proven ? asked[w].concerned(*proven) : std::nullopt) {
                    for (const auto i : *few) {
                        if (!out[i].more) {
                            judge(i);
                        }
                    }
                    return; // explained to all others
                }
                std::erase_if(asking, [&](std::size_t i) {
                    if (!out[i].more) {
                        judge(i);
                    }
                    return out[i].more;
                });
            };
            if (!written.in(text, found) || stopped) {
                misses.late(file);
            } else if (active != 0 && !analysis::parse::TimeLimit::reached()) {
                resumed.leave(file, text);
            }
        }
        for (; stopped && at < files.size(); ++at) {
            if (can_spell(snap, files[at], pass)) { // not even asked of its words
                misses.late(files[at]);
            }
        }
        std::map<std::uint32_t, std::vector<Asking>> declared;
        for (const auto i : members) {
            const NameSubject& subject = *subjects[i];
            const auto& t = snap.symbols();
            const Row up = t.parent[snap.graph().ref(nodes[i]).row];
            const bool top =
                up == analysis::index::SymbolTable::kNoRow || t.name(up) == module_function;
            if (!pass.abroad && hands_out_otherwise(group) && !out[i].more && !subject.member &&
                top) {
                declared[subject.files.front()].push_back({i, &subject, &out[i]});
            }
        }
        for (const auto& [declaring, asking] : declared) {
            ScanMisses::Files missed;
            if (!expired()) {
                find_aliases(snap, scan, workspace, declaring, asking, budget, missed);
            } else {
                missed.late = importers(snap, declaring);
                std::erase_if(missed.late,
                              [&](std::uint32_t importer) { return !files.has(importer); });
            }
            for (const auto& each : asking) {
                misses.add(each.symbol, missed);
            }
        }
        const auto looked_in = languages_read(snap, files, pass);
        for (const auto i : members) {
            out[i].languages = looked_in;
            misses.tell(i, out[i]);
        }
    }
    const auto by_place = [&](const NameUse& a, const NameUse& b) {
        return std::tie(snap.files()[a.file]->path, a.begin) <
               std::tie(snap.files()[b.file]->path, b.begin);
    };
    uses_elsewhere(snap, nodes, scan, out);
    for (auto& uses : out) {
        std::ranges::sort(uses.elsewhere, by_place);
        std::ranges::sort(uses.unexplained, by_place);
        std::ranges::sort(uses.quoted, by_place);
        std::ranges::sort(uses.along, by_place);
        std::ranges::sort(uses.again, by_place);
        std::ranges::sort(uses.taken, by_place);
        std::ranges::sort(uses.aliases, by_place);
    }
    return out;
}

NameUses unexplained_uses(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan) {
    return std::move(unexplained_uses(snap, std::span(&node, 1), scan).front());
}

} // namespace ulsp::indexer
