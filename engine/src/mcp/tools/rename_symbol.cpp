// `rename` renames a symbol at its definition and at every reference
// the resolver proved means it. What is not proven stops it: a reference the
// index only guessed (a candidate edge, a heuristic receiver, a caller that
// also uses another symbol of the name), and a use of the name no edge explains
// (index/name_uses.hpp) — either one renamed wrongly or left behind breaks the
// code. So does another definition that may be the symbol's too (index/symbol_parts.hpp):
// a C# partial class is not renamed by halves. A method is renamed with what it overrides and
// what overrides it (index/name_family.hpp), and a base that is not indexed and may declare it
// stops it. The caller reads the listed lines and says which are which: `allow_heuristic` renames
// them, `keep` leaves them. A use through an accessor of another language (`cart.getSize()` of
// Kotlin's `size`) is proven and not the name: `keep` alone passes it. So it is with another thing
// that has the new name and hides this one, or is hidden (rename_taken.hpp).
#include "mcp/tools/rename_symbol.hpp"

#include "engine/core/count.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/other_case.hpp"
#include "index/short_names.hpp"
#include "index/trusted_sites.hpp"
#include "mcp/tools/bounded_lists.hpp"
#include "mcp/tools/refuse_unseen.hpp"
#include "mcp/tools/rename_accessors.hpp"
#include "mcp/tools/rename_family.hpp"
#include "mcp/tools/rename_hand_outs.hpp"
#include "mcp/tools/rename_modules.hpp"
#include "mcp/tools/rename_otherwise.hpp"
#include "mcp/tools/rename_own_file.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp/tools/rename_taken.hpp"

#include <algorithm>
#include <limits>
#include <map>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

using Site = RenameSite;
using Place = std::pair<std::uint32_t, std::uint32_t>; // file, offset

class Renaming {
public:
    Renaming(const ToolEnv& env, const RenameParams& params, indexer::Row row)
        : env_(env), snap_(*env.snap), p_(params), row_(row), node_(snap_.row_node(row)),
          old_name_(snap_.symbols().name(row)) {
        const auto v = indexer::view(snap_, node_);
        target_ = old_name_ + " → " + p_.new_name + " " + indexer::symbol_handle(snap_, row_) +
                  " (" + v.path + ":" + std::to_string(v.line) + ")";
    }

    render::Frame run() {
        render::Frame f;
        if (!collect(f) || !hand_out(f)) {
            return f;
        }
        if (!uses_.complete && env_.deadline.passed()) {
            // Neither what is left nor how the found places spell the name was read.
            f.status = "refused";
            f.summary = target_ + ": the search for the uses of '" + old_name_ +
                        "' took all the time of this answer, " +
                        core::counted(uses_.unread, "file") + " not read yet; nothing was written";
            f.body = "fix: ask again: the search goes on where it stopped\n";
            f.next.push_back(same_again());
            return f;
        }
        OpenSites open; // not proven
        for (const Site& s : sites_) {
            if (s.kind != Site::Kind::proven) {
                open.push_back(&s);
            }
        }
        const bool unread = !not_read_reason(snap_, uses_, p_.keep).empty();
        WriteRequest request;
        request.tool = "rename";
        request.target = target_;
        request.apply = p_.apply;
        request.again = again();
        request.keeps_edits = std::ranges::any_of(
            kept_, [](const auto& each) { return each.second.kind == Site::Kind::proven; });
        if (auto refused = refuse_unseen(env_, request, family_.nodes, p_.new_name)) {
            return std::move(*refused);
        }
        std::string notes = renamed_all_the_same(snap_, definitions_, p_.keep);
        taken_ = taken_name(env_, p_, family_, written_places(open));
        own_ = own_file_after(snap_, row_, p_.new_name, p_.keep);
        if (!unread) {
            ask_of_what_stays();
            if (auto refused = refuse_idle(env_, request, p_.keep)) {
                return std::move(*refused);
            }
        }
        // A guess can be allowed, what nobody looked at cannot: a part of the uses written breaks
        // the others.
        const bool blocked = !accessors_.empty() || !otherwise_.empty() || !hidden_.empty() ||
                             !taken_.reason.empty() || !own_.reason.empty() || unread ||
                             (!p_.allow_heuristic && (!open.empty() || !family_.outside.empty()));
        notes += renamed_with_it(snap_, family_, proven_family_) +
                 outside_lines(snap_, family_, blocked && !p_.allow_heuristic);
        notes += accessor_lines(snap_, accessors_, p_.new_name);
        notes += otherwise_lines(snap_, otherwise_, p_.new_name) +
                 hidden_lines(snap_, hidden_, p_.new_name) +
                 whole_name_line(snap_, row_, p_.new_name) + own_.lines;
        if (!p_.allow_heuristic) {
            notes += open_site_lines(snap_, open);
        } else if (!open.empty()) {
            notes += std::to_string(open.size()) + " of these edits are at uses not proven to mean "
                                                   "this symbol\n";
        }
        notes += not_read_lines(snap_, uses_, p_.keep);
        notes += taken_.lines;
        notes += kept_lines(snap_, old_name_, kept_);
        notes += left_lines(snap_, uses_) + stays_lines(snap_, keys_.stays) +
                 elsewhere_lines(snap_, elsewhere_) +
                 presumed_lines(snap_, uses_.presumed, sites_, elsewhere_);
        if (blocked && p_.apply) {
            f.status = "refused";
            f.summary = target_ + ": " + reason(open) + "; nothing was written";
            f.body = "proven sites: " + std::to_string(proven_) + "\n" +
                     within(notes, room_beside(f, again()));
            offer(f, open);
            audit(env_, request, "refused unproven=" + std::to_string(open.size()));
            return f;
        }
        request.notes = std::move(notes);
        auto all = edits_of(open);
        if (!own_.to.empty() && all.try_emplace(own_.file).second && !text_of(own_.file, f)) {
            return f; // of a `mod title;` the file goes along that none of the edits may be in
        }
        request.last = own_.file;
        request.last_to = own_.to;
        request.fault = p_.fault;
        for (auto& [file, edits] : all) {
            request.files.push_back({file, texts_.at(file), std::move(edits)});
        }
        f = commit(env_, request);
        if (blocked && f.status == "preview") {
            f.summary += "; " + reason(open) + ", so apply is refused";
            f.next.clear();
            offer(f, open);
        }
        return f;
    }

private:
    /// The family and the uses of the name. A definition that may be the symbol's is renamed where
    /// allow_heuristic says that it is, and with all that asks for: what uses it would name
    /// nothing.
    void search() {
        family_ = indexer::name_family(snap_, node_, name_scan(env_, rename_limit));
        proven_family_ = family_.nodes.size();
        // Who says what the unproven ones are is told of every one.
        const bool all = p_.allow_heuristic || !p_.keep.empty();
        auto scan =
            name_scan_to_write(env_, all ? std::numeric_limits<std::size_t>::max() : rename_limit);
        scan.again = scan.modules_told = true; // spell_modules()
        do {
            uses_ = indexer::family_uses(snap_, family_, scan);
        } while (p_.allow_heuristic &&
                 indexer::take_in(snap_, family_,
                                  open_definitions(snap_, old_name_, uses_.unexplained, p_.keep),
                                  name_scan(env_, rename_limit)));
    }

    /// Every site with its text checked. False: a file drifted, `f` says so.
    bool collect(render::Frame& f) {
        std::map<std::pair<std::uint32_t, std::uint32_t>, Site> found;
        search();
        for (const auto each : family_.nodes) {
            for (const auto twin : snap_.graph().entity(each)) {
                const auto row = snap_.graph().ref(twin).row;
                const auto file = snap_.row_file(row);
                const auto& defs = snap_.files()[file]->extracted->facts().defs;
                const auto& name = defs.name_range[snap_.row_def(row)];
                const auto* text = text_of(file, f);
                if (text == nullptr) {
                    return false;
                }
                const auto at = indexer::identifier_in(*text, name.bytes, old_name_); // `"name"`
                found[{file, at.begin}] = {
                    file, at.begin, name.start_line + 1, Site::Kind::proven, {}};
                definitions_[{file, at.begin}] = row == row_ ? kOwnLine : name.start_line + 1;
            }
        }
        for (const auto& s : indexer::family_sites(snap_, family_, name_scan(env_, rename_limit))) {
            const auto* text = text_of(s.file, f);
            if (text == nullptr) {
                return false;
            }
            const auto at = indexer::identifier_in(*text, {s.begin, s.end}, old_name_);
            if (std::string_view(*text).substr(at.begin, at.end - at.begin) != old_name_) {
                if (indexer::says_otherwise(snap_, family_, s, *text) &&
                    !p_.keep.covers(snap_.files()[s.file]->path, s.line + 1)) {
                    otherwise_.push_back({s.file, s.begin, s.end, s.line, line_at(*text, s.begin)});
                }
                continue;
            }
            found.try_emplace(
                {s.file, at.begin},
                Site{s.file,
                     at.begin,
                     s.line + 1 +
                         static_cast<std::uint32_t>(
                             std::count(text->begin() + s.begin, text->begin() + at.begin, '\n')),
                     s.certain ? Site::Kind::proven : Site::Kind::candidate,
                     {}});
        }
        for (const auto& s : indexer::family_short_sites(snap_, family_)) {
            if (text_of(s.file, f) == nullptr) {
                return false;
            }
            found.try_emplace({s.file, s.begin},
                              Site{s.file,
                                   s.begin,
                                   s.line + 1,
                                   s.certain ? Site::Kind::proven : Site::Kind::candidate,
                                   {},
                                   s.as});
        }
        indexer::drop_explained(snap_, node_, uses_.aliases);
        auto accessors = accessors_to_edit(snap_, family_, uses_, p_.keep,
                                           [&](std::uint32_t file) { return text_of(file, f); });
        if (!accessors) {
            return false;
        }
        accessors_ = std::move(*accessors);
        for (const auto* proven : {&uses_.along, &uses_.taken}) {
            for (const auto& use : *proven) {
                found[{use.file, use.begin}] = {
                    use.file, use.begin, use.line + 1, Site::Kind::proven, {}};
            }
        }
        const std::string brief(indexer::short_name(snap_, row_));
        for (const auto& use : uses_.unexplained) {
            const bool is_brief = !brief.empty() && use.end - use.begin == brief.size();
            Site site{use.file,     use.begin,
                      use.line + 1, Site::Kind::unexplained,
                      use.code,     is_brief ? brief : std::string()};
            const auto* text = text_of(use.file, f);
            if (text == nullptr) {
                return false;
            }
            if (auto word = text->substr(use.begin, use.end - use.begin);
                word != old_name_ && indexer::same_but_for_case(word, old_name_)) {
                site.as = std::move(word); // `OPEN()` of PHP
                site.now = p_.new_name;
            }
            found.try_emplace({use.file, use.begin}, std::move(site));
        }
        for (const auto& use : uses_.again) {
            found.try_emplace({use.file, use.begin}, Site{use.file, use.begin, use.line + 1,
                                                          Site::Kind::definition, use.code});
        }
        for (const auto& s : indexer::trusted_sites(snap_, node_)) {
            const auto* text = text_of(s.file, f);
            if (text == nullptr) {
                return false;
            }
            const auto at = indexer::identifier_in(*text, {s.begin, s.end}, old_name_);
            found[{s.file, at.begin}] = {s.file, at.begin, s.line + 1, Site::Kind::trusted,
                                         line_at(*text, at.begin)};
        }
        const auto text_in = [&](std::uint32_t file) { return text_of(file, f); };
        if (!spell_modules(env_, p_, node_, uses_.complete, text_in, found, otherwise_, hidden_)) {
            return false;
        }
        const auto scan = name_scan(env_, rename_limit);
        for (indexer::SharedWords shared(snap_, scan); auto& [place, site] : found) {
            const auto* text = text_of(site.file, f);
            if (text == nullptr) {
                return false;
            }
            if (site.kind == Site::Kind::candidate) {
                site.code = line_at(*text, site.begin);
            }
            if (site.as.empty() &&
                spells_another(snap_, shared, site.file, site.begin, old_name_)) {
                if (!p_.keep.covers(snap_.files()[site.file]->path, site.line)) {
                    otherwise_.push_back({site.file, site.begin, site.begin, site.line - 1,
                                          line_at(*text, site.begin)});
                }
                continue;
            }
            sites_.push_back(std::move(site));
        }
        set_kept_aside();
        return true;
    }

    /// From here on those that `keep` has are no sites. A definition is no use, and never is kept.
    void set_kept_aside() {
        std::vector<Site> left;
        for (Site& site : sites_) {
            const Place place{site.file, site.begin};
            if (!definitions_.contains(place) && keeps(site.file, site.line)) {
                site.code = line_at(texts_.at(site.file), site.begin);
                kept_.insert_or_assign(place, std::move(site)); // what is known of it by now
            } else {
                left.push_back(std::move(site));
            }
        }
        sites_ = std::move(left);
    }

    bool keeps(std::uint32_t file, std::uint32_t line) const {
        return p_.keep.covers(snap_.files()[file]->path, line);
    }

    /// An entry of `keep` may name what an answer lists and no rename writes.
    void ask_of_what_stays() const {
        for (const auto* uses : {&uses_.presumed, &uses_.quoted, &uses_.aliases, &keys_.stays}) {
            for (const auto& use : *uses) {
                static_cast<void>(keeps(use.file, use.line + 1));
            }
        }
        for (const Site& site : elsewhere_) {
            static_cast<void>(keeps(site.file, site.line));
        }
    }

    /// Moves the names that files hand it out by along with who takes it from them.
    bool hand_out(render::Frame& f) {
        auto keys = follow_hand_outs(
            snap_, node_, p_.allow_heuristic, name_scan(env_, rename_limit),
            [&](std::uint32_t file) { return text_of(file, f); }, sites_);
        if (!keys) {
            return false;
        }
        keys_ = std::move(*keys);
        set_kept_aside(); // of the names it is handed out by too
        std::erase_if(uses_.quoted, [&](const indexer::NameUse& use) { // `exports['open']`
            return keys_.along.contains({use.file, use.begin});
        });
        std::erase_if(uses_.presumed, [&](const indexer::NameUse& use) {
            return kept_.contains({use.file, use.begin});
        });
        elsewhere_ = leave_proven_elsewhere(snap_, old_name_, sites_);
        proven_ = std::ranges::count(sites_, Site::Kind::proven, &Site::kind);
        return true;
    }

    const std::string* text_of(std::uint32_t file, render::Frame& f) {
        auto it = texts_.find(file);
        if (it == texts_.end()) {
            auto text = fresh_text(env_, file, f);
            if (!text) {
                return nullptr;
            }
            it = texts_.emplace(file, std::move(*text)).first;
        }
        return &it->second;
    }

    /// Whether the new name is put at `s`, one of sites_.
    bool is_written(const Site& s, const OpenSites& open) const {
        return s.kind == Site::Kind::proven ||
               (p_.allow_heuristic && std::ranges::binary_search(open, &s));
    }

    /// Where the whole new name is put, not what is short for it.
    std::vector<indexer::SitePlace> written_places(const OpenSites& open) const {
        std::vector<indexer::SitePlace> out;
        for (const Site& s : sites_) {
            if ((s.as.empty() || s.now == p_.new_name) && is_written(s, open)) {
                out.push_back({s.file, s.begin});
            }
        }
        return out;
    }

    /// By file. A plan has a copy of the text too, which no place may ask for: that is the file's
    /// length for each of them.
    std::map<std::uint32_t, std::vector<edit::TextEdit>> edits_of(const OpenSites& open) {
        std::map<std::uint32_t, std::vector<edit::TextEdit>> out;
        OpenSites renamed;
        std::vector<indexer::SitePlace> places;
        for (const Site& s : sites_) {
            if (!is_written(s, open)) {
                continue;
            }
            if (!s.now.empty()) { // not the new name
                out[s.file].push_back(name_edit(snap_.files()[s.file]->path, texts_.at(s.file),
                                                s.begin, s.as, s.now));
                continue;
            }
            renamed.push_back(&s);
            places.push_back({s.file, s.begin});
        }
        // Read to the end, whatever the search took: these are the edits themselves.
        auto scan = name_scan(env_, rename_limit);
        scan.expired = [this] { return env_.deadline.stop().stop_requested(); };
        const auto spelled = indexer::renamed_spellings(snap_, node_, places, p_.new_name, scan);
        for (std::size_t i = 0; i < renamed.size(); ++i) {
            const Site& s = *renamed[i];
            const bool along = keys_.along.contains({s.file, s.begin});
            const std::string now = s.as.empty()
                                        ? (along ? p_.new_name : spelled[i].text)
                                        : std::string(indexer::shortened(snap_, row_, p_.new_name));
            keep_projected(out[s.file], spelled[i], old_name_);
            out[s.file].push_back(name_edit(snap_.files()[s.file]->path, texts_.at(s.file), s.begin,
                                            s.as.empty() ? old_name_ : s.as, now));
        }
        return out;
    }

    std::string reason(const OpenSites& open) const {
        if (!accessors_.empty()) {
            return accessor_reason(accessors_.size());
        }
        if (!otherwise_.empty()) {
            return otherwise_reason(otherwise_.size());
        }
        if (!hidden_.empty()) {
            return hidden_reason(hidden_.size(), p_.new_name);
        }
        std::string out;
        const auto add = [&](const std::string& why) {
            out += (out.empty() || why.empty() ? "" : " and ") + why;
        };
        if (!p_.allow_heuristic) {
            add(open_reason(open, uses_.more));
            add(outside_reason(snap_, family_));
        }
        add(taken_.reason);
        add(own_.reason);
        return out.empty() ? not_read_reason(snap_, uses_, p_.keep) : out;
    }

    /// This call as a preview, naming the symbol by handle.
    render::Call again() const {
        return env_.call.without("apply").with("handle",
                                               render::quote(indexer::symbol_handle(snap_, row_)));
    }

    render::Call same_again() const { return p_.apply ? again().with("apply", "true") : again(); }

    /// What gets past a refusal: settle, rename the unproven too or search on, or keep them.
    void offer(render::Frame& f, const OpenSites& open) const {
        constexpr std::size_t few = 12;
        if (snap_.status().pending != 0 || snap_.status().unreadable != nullptr) {
            f.next.push_back({"settle", {}});
        }
        if (!taken_.reason.empty() || !own_.reason.empty()) { // that is to be done first
            if (taken_.ask_again) {
                detail::offer(f, same_again());
            }
            return;
        }
        if (accessors_.empty() && otherwise_.empty() && hidden_.empty()) { // `keep` alone passes
            const bool guess =
                p_.allow_heuristic || !open.empty() || !family_.outside.empty(); // else ask again
            detail::offer(f, guess ? again().with("allow_heuristic", "true") : again());
        }
        const auto unproven = p_.allow_heuristic ? OpenSites{} : open;
        const auto listed =
            unproven.size() + accessors_.size() + otherwise_.size() + hidden_.size();
        if (listed != 0 && listed <= few) {
            const auto places =
                places_to_keep(snap_, unproven, {&accessors_, &otherwise_, &hidden_});
            detail::offer(f, again().with("keep", p_.keep.json(places)));
        }
    }

    const ToolEnv& env_;
    const indexer::IndexSnapshot& snap_;
    const RenameParams& p_;
    indexer::Row row_;
    std::uint32_t node_;
    indexer::NameFamily family_;
    std::size_t proven_family_ =
        0; // how many of its nodes: those after them allow_heuristic took in
    std::string old_name_;
    std::string target_;
    std::map<std::uint32_t, std::string> texts_;
    indexer::NameUses uses_;
    std::vector<Site> sites_; // by file, then offset; not the kept ones
    SitesByPlace kept_;
    DefinitionLines definitions_;
    std::vector<Site> elsewhere_; // that are another's, whoever took them for ours
    std::vector<indexer::NameUse> accessors_;
    std::vector<indexer::NameUse> otherwise_; // says_otherwise()
    std::vector<indexer::NameUse> hidden_;    // where the new name is something else
    TakenName taken_;
    OwnFile own_;
    RenamedKeys keys_;
    std::ptrdiff_t proven_ = 0;
};

} // namespace

render::Frame rename_symbol(const ToolEnv& env, const RenameParams& params,
                            analysis::index::Row row) {
    return Renaming(env, params, row).run();
}

} // namespace ulsp::mcp::detail
