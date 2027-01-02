// The pass over the files: which can spell the names at all, where they do,
// and what each occurrence comes to (index/name_verdict.hpp).
#include "engine/index/name_uses.hpp"

#include "engine/core/helpers.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/scan_progress.hpp"
#include "index/accessor_uses.hpp"
#include "index/asked_name.hpp"
#include "index/file_judge.hpp"
#include "index/file_text.hpp"
#include "index/files_ahead.hpp"
#include "index/known_words.hpp"
#include "index/name_pages.hpp"
#include "index/name_verdict.hpp"
#include "index/other_case.hpp"
#include "index/scan_misses.hpp"
#include "index/scanned_files.hpp"
#include "index/text_lines.hpp"
#include "index/through_bases.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <utility>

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
                  ScanTime& time, ScanMisses::Files& unread) {
    auto from = importers(snap, file);
    std::erase_if(from, [files = ScannedFiles(snap, scan)](std::uint32_t importer) {
        return !files.has(importer);
    });
    if (time.over()) {
        unread.late = std::move(from);
        return;
    }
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
        FileNames names(snap, file, held.view(), workspace, scan);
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
        if (time.over()) {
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
        FileNames names(snap, importer, text.view(), workspace, scan);
        Lines lines(text.view());
        for (const auto& each : exported) {
            auto& aliases = each.first->aliases;
            const auto begins = names.in_time(std::vector<std::uint32_t>{},
                                              [&] { return names.imports_of(file, each.second); });
            for (const auto begin : begins) {
                if (aliases.size() < scan.limit) {
                    aliases.push_back(lines.use(importer, begin, 0));
                }
            }
        }
        if (analysis::parse::TimeLimit::reached()) {
            unread.late.insert(at, from.end());
            return;
        }
    }
}

/// What is known of each of `nodes`; null for one that is no definition, or that the time did not
/// reach. Whether definitions of one name in one file are one symbol, its tree tells: a tenth of
/// all the time for the 17,000 that nothing uses in Spark.
std::vector<std::optional<NameSubject>> subjects_of(const IndexSnapshot& snap,
                                                    std::span<const std::uint32_t> nodes,
                                                    const NameScan& scan, core::Helpers& helpers,
                                                    ScanTime& time) {
    const auto row_of = [&](std::size_t i) { return snap.graph().ref(nodes[i]).row; };
    // Definitions of one full name that follow each other are one part: SymbolParts knows them for
    // the same symbol then.
    const std::size_t parts = helpers.threads() == 1 ? 1 : helpers.threads() * 16;
    std::vector<std::size_t> begins{0};
    for (std::size_t i = 1; i < nodes.size(); ++i) {
        const auto [row, before] = std::pair(row_of(i), row_of(i - 1));
        if (i - begins.back() >= std::max<std::size_t>(nodes.size() / parts, 1) &&
            row != kNoIndex && before != kNoIndex &&
            snap.symbols().qname_sid[row] != snap.symbols().qname_sid[before]) {
            begins.push_back(i);
        }
    }
    begins.push_back(nodes.size());
    std::vector<std::optional<NameSubject>> out(nodes.size());
    NamesakeLists lists;
    helpers.each(begins.size() - 1, [&](std::size_t part) {
        SymbolParts all_parts(snap, scan);
        for (auto i = begins[part]; i < begins[part + 1]; ++i) {
            if (row_of(i) != kNoIndex && !time.over()) {
                out[i].emplace(snap, nodes[i], lists, all_parts);
            }
        }
    });
    return out;
}

/// Whether code of another file than its own can name it.
bool seen_in_other_files(const NameSubject& subject) {
    constexpr auto none = analysis::index::SymbolTable::kNoRow;
    return !subject.file_only && subject.enclosing == none && subject.blocked == none &&
           subject.quoted == none && subject.grouped == none;
}

/// NameUses::passed_over by the source that is over the size limit.
void pass_over_large(const IndexSnapshot& snap, const NameScan& scan, const Pass& pass,
                     const FileJudge& judge, std::span<const std::size_t> members, ScanTime& time,
                     ScanMisses& misses, std::vector<NameUses>& out) {
    constexpr std::uintmax_t most_searched = std::uintmax_t{64}
                                             << 20; // else it is told unlooked at
    const auto& large = snap.status().too_large;
    if (large == nullptr || scan.only) {
        return;
    }
    for (const UnreadFile& file : *large) {
        if (!reads(file.language, pass)) {
            continue;
        }
        if (time.over()) {
            misses.late(kNoIndex);
            continue;
        }
        std::error_code failed;
        const auto size =
            std::filesystem::file_size(scan.root / core::path_from_utf8(file.path), failed);
        if (failed == std::errc::no_such_file_or_directory ||
            failed == std::errc::not_a_directory) {
            continue; // gone since
        }
        std::optional<std::vector<std::size_t>> named; // of one that cannot be read nobody knows
        if (!failed && size <= most_searched) {
            if (const FileText text(scan, file.path); text.present()) {
                named = judge.writers(text.view());
            }
        }
        for (const auto i : named ? std::span<const std::size_t>(*named) : members) {
            out[i].passed_over.push_back(file);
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
    std::vector<bool> first(nodes.size()); // of the definitions of one symbol
    ScanTime time(scan);
    ThroughBases through(snap, scan, time);
    std::set<const void*> families;
    const ScannedFiles files(snap, scan);
    ParseBudget budget(scan.most_parsed);
    // A budget goes to the files in their order: each has to know what those before it took.
    core::Helpers helpers(budget.endless() ? scan.threads : 1);
    ResumedScan resumed(snap, nodes, scan);
    std::map<std::string_view, std::size_t> all; // the files of a group
    const auto files_of = [&](std::string_view group) {
        const auto [it, fresh] = all.try_emplace(group, 0);
        if (fresh) {
            const PassFiles read(snap, {group});
            for (std::uint32_t at = 0; at < files.size(); ++at) {
                it->second += read.can_spell(files[at]) ? 1U : 0U;
            }
        }
        return it->second;
    };
    const auto subjects = subjects_of(snap, nodes, scan, helpers, time);
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto row = snap.graph().ref(nodes[i]).row;
        if (row == kNoIndex) {
            continue;
        }
        through.tell(nodes[i], out[i]);
        if (!subjects[i]) {
            out[i].complete = false; // the time was up: nothing was looked for
            out[i].unread = files_of(speech(snap.symbols().language(row)));
            continue;
        }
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
        std::deque<AskedName> asked; // where each is, it stays
        std::unordered_map<std::string_view, std::size_t> words;
        const auto want = [&](std::string_view name, std::size_t i) {
            const auto [it, fresh] = words.try_emplace(name, asked.size());
            if (fresh) {
                asked.emplace_back(snap, name);
            }
            asked[it->second].add(i, *subjects[i]);
        };
        // Its name, its name as an attribute, and the calls that run it under another one.
        const auto words_of = [&](std::size_t i) {
            std::vector<std::string_view> spellings{subjects[i]->name};
            if (!subjects[i]->attribute.empty()) {
                spellings.push_back(subjects[i]->attribute);
            }
            const bool told =
                scan.modules_told && !subjects[i]->member && subjects[i]->language == "elixir";
            if (!pass.abroad && !told) {
                std::ranges::copy(run_words(snap, *subjects[i]), std::back_inserter(spellings));
            }
            return spellings;
        };
        for (const auto i : members) {
            for (const auto word : words_of(i)) {
                want(word, i);
            }
        }
        std::vector<std::string_view> spelled;
        std::ranges::transform(asked, std::back_inserter(spelled), &AskedName::text);
        KnownWords known(snap, scan, std::move(spelled));
        const PassFiles read(snap, pass);
        const auto may_have_one = [&](std::uint32_t file) {
            return !read.words_tell(file) || known.may_have_one(file);
        };
        // The path of the one at `at`, where it is read.
        const auto reads = [&](std::uint32_t at) -> const std::string* {
            const auto file = files[at];
            return read.can_spell(file) && may_have_one(file) ? &snap.files()[file]->path : nullptr;
        };
        WorkspaceWords workspace(snap, scan.root, group);
        const FileJudge judge(snap, scan, pass, {subjects, first, out}, asked, workspace, budget,
                              time);
        std::size_t active = members.size();
        ScanMisses misses;
        std::vector<std::size_t> ended; // since the names were told
        const auto add = [&](const FoundUse& found, bool judged) {
            NameUses& uses = out[found.symbol];
            auto& list = uses.*found.list;
            if (uses.more || (found.list == &NameUses::quoted && list.size() >= scan.limit)) {
                return; // it was judged beside the file that had the last of them
            }
            if (judged) {
                resumed.found(found);
            }
            list.push_back(found.use);
            if (resumed.counts(found) && FileJudge::counted(scan, uses) == scan.limit) {
                uses.more = true;
                --active;
                ended.push_back(found.symbol);
                resumed.done_with(found.symbol);
            }
        };
        const auto take = [&](JudgedFile judged) {
            if (const auto earlier = resumed.enter(
                    judged.kept, [&](std::size_t i) { return FileJudge::counted(scan, out[i]); })) {
                std::ranges::for_each(*earlier, [&](const auto& found) { add(found, false); });
                return;
            }
            if (judged.kept) { // of other files before it
                judged = judge.judge(judged.file, resumed, true);
            }
            std::ranges::for_each(judged.found, [&](const auto& found) { add(found, true); });
            for (const auto i : judged.left) {
                misses.left(i, judged.file);
            }
            for (const auto i : judged.passed) {
                const auto& record = *snap.files()[judged.file];
                out[i].passed_over.push_back({record.path, why_unread(record)});
            }
            if (judged.late) {
                misses.late(judged.file);
            } else if (judged.whole && active != 0) {
                resumed.leave(judged.file, judged.content);
            }
        };
        // Those judged at once know little of what the others find, and look for a common name that
        // two of them together end the search for: few at first, more once such names are gone. And
        // many then, for each time the threads wait for the one that has the longest file.
        std::vector<std::uint32_t> together;
        std::size_t most = helpers.threads();
        const auto judge_them = [&] {
            std::vector<std::size_t> longest(together.size());
            std::iota(longest.begin(), longest.end(), 0U);
            if (helpers.threads() > 1) { // the first: what is begun last is waited for
                std::ranges::stable_sort(longest, std::ranges::greater{}, [&](std::size_t i) {
                    return snap.files()[together[i]]->def_nodes.size(); // goes with its length
                });
            }
            std::vector<JudgedFile> judged(together.size());
            helpers.each(together.size(), [&](std::size_t i) {
                judged[longest[i]] = judge.judge(together[longest[i]], resumed);
            });
            together.clear();
            std::ranges::for_each(judged, [&](JudgedFile& each) { take(std::move(each)); });
            most = std::min(most * 2, helpers.threads() == 1 ? 1 : helpers.threads() * 256);
            std::set<std::size_t> shorter;
            for (const auto i : std::exchange(ended, {})) {
                for (const auto word : words_of(i)) {
                    shorter.insert(words.at(word));
                }
            }
            for (const auto name : shorter) {
                std::erase_if(asked[name].symbols(), [&](std::size_t i) { return out[i].more; });
            }
        };
        FilesAhead ahead(scan.root);
        std::uint32_t at = 0;
        for (; at < files.size() && active != 0; ++at) {
            const auto file = files[at];
            if (!read.can_spell(file)) {
                continue;
            }
            if (time.over()) {
                break;
            }
            if (scan.reading) {
                scan.reading(at + 1U, files.size());
            }
            if (!may_have_one(file)) {
                continue;
            }
            ahead.before(at, files.size(), reads);
            together.push_back(file);
            if (together.size() >= most) {
                judge_them();
            }
        }
        if (active != 0) {
            judge_them();
        }
        for (; time.was_over() && active != 0 && at < files.size(); ++at) {
            if (read.can_spell(files[at])) { // not even asked of its words
                misses.late(files[at]);
            }
        }
        pass_over_large(snap, scan, pass, judge, members, time, misses, out);
        if (const auto shut = unreadable_for(snap, pass); !shut.empty()) {
            for (const auto i : members) {
                if (seen_in_other_files(*subjects[i])) {
                    auto& its = out[i].unreadable; // what the pass at home has is there
                    its.insert(its.end(), shut.begin(), shut.end());
                }
            }
        }
        std::map<std::uint32_t, std::vector<Asking>> by_file;
        for (const auto i : members) {
            const NameSubject& subject = *subjects[i];
            const auto& t = snap.symbols();
            const Row up = t.parent[snap.graph().ref(nodes[i]).row];
            const bool top =
                up == analysis::index::SymbolTable::kNoRow || t.name(up) == module_function;
            if (!pass.abroad && hands_out_otherwise(group) && !out[i].more && !subject.member &&
                top) {
                by_file[subject.files.front()].push_back({i, &subject, &out[i]});
            }
        }
        // Each file is about symbols that no other declares.
        const std::vector<std::pair<std::uint32_t, std::vector<Asking>>> declared(by_file.begin(),
                                                                                  by_file.end());
        std::vector<ScanMisses::Files> missed(declared.size());
        helpers.each(declared.size(), [&](std::size_t i) {
            const auto& [file, asking] = declared[i];
            find_aliases(snap, scan, workspace, file, asking, budget, time, missed[i]);
        });
        for (std::size_t i = 0; i < declared.size(); ++i) {
            for (const auto& each : declared[i].second) {
                misses.add(each.symbol, missed[i]);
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
    if (scan.again) { // whoever writes
        uses_in_another_case(snap, nodes, scan, out);
    }
    for (auto& uses : out) {
        std::ranges::sort(uses.elsewhere, by_place);
        std::ranges::sort(uses.unexplained, by_place);
        std::ranges::sort(uses.quoted, by_place);
        std::ranges::sort(uses.along, by_place);
        std::ranges::sort(uses.again, by_place);
        std::ranges::sort(uses.presumed, by_place);
        std::ranges::sort(uses.taken, by_place);
        std::ranges::sort(uses.aliases, by_place);
        std::ranges::sort(uses.unreadable, {}, &UnreadFile::path);
        std::ranges::sort(uses.passed_over, {}, &UnreadFile::path);
        const auto again = std::ranges::unique(uses.passed_over, {}, &UnreadFile::path);
        uses.passed_over.erase(again.begin(), again.end()); // one writes both names of a symbol
    }
    return out;
}

NameUses unexplained_uses(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan) {
    return std::move(unexplained_uses(snap, std::span(&node, 1), scan).front());
}

} // namespace ulsp::indexer
