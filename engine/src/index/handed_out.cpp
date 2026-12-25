// Two ends of one name. `m.open()` of `const m = require('./m')` is proven by the name that a
// definition of m.js has, and what is called so for m's importers is the key of what it exports:
// a rename that writes the one and not the other breaks every importer. Which end moves is told by
// who is written: an importer, and the key goes along; nobody, and the key is somebody else's.
#include "engine/core/error.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/name_family.hpp"
#include "index/file_text.hpp"
#include "index/name_verdict.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::index::SymbolTable;

namespace {

/// `text` at `begin` for a reader: the place, its line and that line's code.
NameUse place_at(std::uint32_t file, std::string_view text, std::uint32_t begin, std::size_t size) {
    constexpr std::size_t longest = 160;
    const auto before = text.substr(0, begin);
    const auto line = before.rfind('\n') + 1; // npos + 1 is 0
    const auto from = std::min(text.find_first_not_of(" \t", line), text.size());
    const auto code = text.substr(from, text.find('\n', from) - from);
    return {file, begin, begin + static_cast<std::uint32_t>(size),
            static_cast<std::uint32_t>(std::ranges::count(before, '\n')),
            core::one_line(std::string(core::utf8::head(code, longest)))};
}

/// What is written, by file.
using Written = std::map<std::uint32_t, std::vector<std::uint32_t>>;

class HandOuts {
public:
    HandOuts(const IndexSnapshot& snap, const NameSubject& subject, const Written& written,
             bool allowed, const NameScan& scan)
        : snap_(snap), subject_(subject), written_(written), allowed_(allowed), scan_(scan),
          lua_(speech(subject.language) == speech("lua")) {}

    HandedOut run() {
        for (const auto& [file, places] : written_) {
            const bool member = reached_by(file, places);
            for (const QueryEdge& e : snap_.graph().out(snap_.file_node(file))) {
                const NodeRef& to = snap_.graph().ref(e.node);
                if (e.kind == EdgeKind::imports && to.row == kNoIndex && to.file != file &&
                    (member || !lua_)) { // Lua's globals need nothing of the file they are from
                    takers_[to.file].push_back(file);
                }
            }
        }
        std::set<std::uint32_t> files(subject_.files.begin(), subject_.files.end());
        for (const auto& [file, places] : written_) {
            files.insert(file);
        }
        for (const auto file : files) {
            look(file);
        }
        std::ranges::sort(out_.doubtful);
        const auto again = std::ranges::unique(out_.doubtful);
        out_.doubtful.erase(again.begin(), again.end());
        return std::move(out_);
    }

private:
    /// Keeps what `places` of `file` are members of, `api` of `api.open()`. Whether any is.
    bool reached_by(std::uint32_t file, const std::vector<std::uint32_t>& places) {
        const FileText text(scan_, snap_.files()[file]->path);
        bool member = false;
        for (const auto begin : places) {
            auto before = text.view().substr(0, begin);
            if (!before.ends_with('.')) {
                continue;
            }
            member = true;
            before.remove_suffix(before.ends_with("?.") ? 2 : 1);
            const auto from = std::ranges::find_if_not(before | std::views::reverse, name_byte);
            through_[file].emplace(from.base(), before.end());
        }
        return member;
    }

    /// Whether a place that is written has the name from what variable `holder` of `file` holds.
    bool through(std::uint32_t file, std::string_view holder) const {
        const auto by = [&](std::uint32_t user) {
            const auto it = through_.find(user);
            return it != through_.end() && it->second.contains(holder);
        };
        const auto takers = takers_.find(file);
        return !holder.empty() &&
               (by(file) || (takers != takers_.end() && std::ranges::any_of(takers->second, by)));
    }

    /// Whether a written place of `file` is a member of something but what the file imports.
    bool has_holder(std::uint32_t file) const {
        const auto it = through_.find(file);
        const auto& facts = snap_.files()[file]->extracted->surface();
        const auto& bound = facts.imports.bound_names;
        return it != through_.end() &&
               std::ranges::any_of(it->second, [&](std::string_view holder) {
                   return !holder.empty() && std::ranges::none_of(bound, [&](auto name) {
                       return facts.str(name) == holder;
                   });
               });
    }

    void look(std::uint32_t file) {
        const auto& record = *snap_.files()[file];
        if (record.is_config() || speech(record.language()) != speech(subject_.language)) {
            return;
        }
        const FileText text(scan_, record.path);
        if (!text.present()) {
            return;
        }
        const bool declares = subject_.in_file(file);
        const auto takers = takers_.find(file);
        const bool taken = takers != takers_.end();
        if (!declares && !taken && !has_holder(file) &&
            text.view().find("exports") == std::string_view::npos) {
            return; // one of a thousand users: nothing of it is parsed
        }
        WorkspaceWords words(snap_, scan_.root, record.language());
        const analysis::parse::TimeLimit limit(kNamesTime);
        FileNames names(snap_, file, text.view(), words, scan_.stop);
        const auto places = names.hand_outs(subject_);
        const bool whole =
            declares && taken && std::ranges::count(names.exported_as(subject_), "default") != 0;
        if (names.unread() && (declares || taken)) {
            throw core::BudgetExceeded("indexer::handed_out",
                                       "'" + record.path +
                                           "' could not be read in time to tell what it hands '" +
                                           subject_.name + "' out by",
                                       "nothing was written; ask again");
        }
        const auto row = snap_.graph().ref(subject_.nodes.front()).row;
        const bool exported =
            (snap_.symbols().flags[row] & analysis::index::symbol_flags::exported) != 0;
        bool ours = false;               // `module.exports = { open }`
        bool another = false;            // `module.exports = { open: other }`
        std::set<std::string_view> held; // by whom a written place has it: `api.open()`
        for (const auto& [begin, place] : places) {
            const bool given = place.given && !place.another && gives(file, place);
            // `exports.open = () => {}` is where the name comes from, and written as it is. A
            // shorthand is written for its value, which says nothing of who has the key.
            const bool itself = place.defines || (place.given && !shorthand(begin, place) &&
                                                  writes(file, {begin, begin + 1}));
            ours = ours || itself || (place.module && given);
            another = another || (place.module && place.given && !given && !itself);
            if (given && !place.module && through(file, place.holder)) {
                held.insert(place.holder);
            }
        }
        const bool sure = (exported || ours || !held.empty()) && !another;
        if (declares && taken && !sure && !whole && !allowed_) {
            out_.doubtful.insert(out_.doubtful.end(), takers->second.begin(), takers->second.end());
            return;
        }
        const bool guess = declares && taken && !sure && !whole; // every key is as good as another
        for (const auto& [begin, place] : places) {
            if (place.defines || place.another) {
                continue; // renamed as the definition it is, or not this one's
            }
            const bool by_module = place.module && (ours || guess);
            const bool follows = (by_module && taken) || held.contains(place.holder) ||
                                 (guess && place.given && gives(file, place));
            if (follows) {
                out_.follows.push_back(place_at(file, text.view(), begin, subject_.name.size()));
            } else if (by_module && !shorthand(begin, place)) {
                out_.stays.push_back(place_at(file, text.view(), begin, subject_.name.size()));
            }
        }
    }

    /// `{ open }`: the key and its value in one.
    static bool shorthand(std::uint32_t begin, const HandOut& place) {
        return place.given && place.value.first == begin;
    }

    /// Whether what is given at `place` has the subject in it: a place that is written.
    bool gives(std::uint32_t file, const HandOut& place) const { return writes(file, place.value); }

    /// Whether a place that is written begins in these bytes of `file`.
    bool writes(std::uint32_t file, std::pair<std::uint32_t, std::uint32_t> bytes) const {
        const auto it = written_.find(file);
        return it != written_.end() && std::ranges::any_of(it->second, [&](std::uint32_t begin) {
                   return bytes.first <= begin && begin < bytes.second;
               });
    }

    const IndexSnapshot& snap_;
    const NameSubject& subject_;
    const Written& written_;
    bool allowed_;
    const NameScan& scan_;
    bool lua_;
    std::map<std::uint32_t, std::vector<std::uint32_t>> takers_; // who is written and imports it
    std::map<std::uint32_t, std::set<std::string, std::less<>>> through_; // by file that is written
    HandedOut out_;
};

} // namespace

HandedOut handed_out(const IndexSnapshot& snap, std::uint32_t node,
                     std::span<const SitePlace> written, bool allowed, const NameScan& scan) {
    const auto row = snap.graph().ref(node).row;
    if (row == kNoIndex || snap.symbols().parent[row] != SymbolTable::kNoRow) {
        return {};
    }
    const auto language = speech(snap.symbols().language(row));
    if (language != speech("javascript") && language != speech("lua")) {
        return {};
    }
    NamesakeLists lists;
    SymbolParts parts(snap, scan);
    const NameSubject subject(snap, node, lists, parts);
    if (subject.member) {
        return {};
    }
    Written by_file;
    for (const SitePlace& place : written) {
        by_file[place.file].push_back(place.begin);
    }
    return HandOuts(snap, subject, by_file, allowed, scan).run();
}

} // namespace ulsp::indexer
