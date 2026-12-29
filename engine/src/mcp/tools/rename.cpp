// `rename` (write): renames a symbol at its definition and at every reference
// the resolver proved means it. What is not proven stops it: a reference the
// index only guessed (a candidate edge, a heuristic receiver, a caller that
// also uses another symbol of the name), and a use of the name no edge explains
// (index/name_uses.hpp) — either one renamed wrongly or left behind breaks the
// code. So does another definition that may be the symbol's too (index/symbol_parts.hpp):
// a C# partial class is not renamed by halves. A method is renamed with what it overrides and
// what overrides it (index/name_family.hpp), and a base that is not indexed and may declare it
// stops it. The caller reads the listed lines and says which are which: `allow_heuristic` renames
// them, `keep` leaves them. A use through an accessor of another language (`cart.getSize()` of
// Kotlin's `size`) is proven and not the name: `keep` alone passes it.
#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_family.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/symbol_parts.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/session/workspace_host.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/rename_accessors.hpp"
#include "mcp/tools/rename_family.hpp"
#include "mcp/tools/rename_hand_outs.hpp"
#include "mcp/tools/rename_otherwise.hpp"
#include "mcp/tools/rename_sites.hpp"
#include "mcp/tools/write_plan.hpp"

#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <tuple>
#include <utility>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_name = 256;
constexpr std::size_t scan_limit = 5000;

struct RenameParams {
    std::string spec;
    std::string new_name;
    bool apply = false;
    bool allow_heuristic = false;
    detail::Keep keep{{}};
};

bool identifier(std::string_view s) {
    if (s.empty() || (std::isdigit(static_cast<unsigned char>(s.front())) != 0)) {
        return false;
    }
    return std::all_of(s.begin(), s.end(), [](char c) {
        const auto u = static_cast<unsigned char>(c);
        return std::isalnum(u) != 0 || c == '_' || c == '$' || u >= 0x80U;
    });
}

using Site = detail::RenameSite;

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
            f.next.push_back(p_.apply ? again().with("apply", "true") : again());
            return f;
        }
        detail::OpenSites open; // not proven, and not kept
        std::size_t kept = 0;
        for (const Site& s : sites_) {
            if (s.kind == Site::Kind::proven) {
                continue;
            }
            const bool keep = p_.keep.covers(snap_.files()[s.file]->path, s.line);
            kept += keep ? 1 : 0;
            if (!keep) {
                open.push_back(&s);
            }
        }
        const std::size_t pending = snap_.status().pending;
        const bool unread = !uses_.complete || uses_.more || pending != 0;
        // A guess can be allowed, what nobody looked at cannot: a part of the uses written breaks
        // the others.
        const bool blocked = !accessors_.empty() || !otherwise_.empty() || unread ||
                             (!p_.allow_heuristic && (!open.empty() || !family_.outside.empty()));
        std::string notes = detail::renamed_with_it(snap_, family_) +
                            detail::outside_lines(snap_, family_, blocked && !p_.allow_heuristic);
        notes += detail::accessor_lines(snap_, accessors_, p_.new_name);
        notes += detail::otherwise_lines(snap_, otherwise_, p_.new_name);
        notes += detail::own_file_line(snap_, row_);
        if (!p_.allow_heuristic) {
            notes += unproven(open);
        } else if (!open.empty()) {
            notes += std::to_string(open.size()) + " of these edits are at uses not proven to mean "
                                                   "this symbol\n";
        }
        notes += not_read(pending);
        for (const auto other : snap_.exact(p_.new_name)) {
            if (snap_.symbols().name(other) == p_.new_name &&
                snap_.row_file(other) == snap_.row_file(row_) &&
                snap_.symbols().parent[other] == snap_.symbols().parent[row_]) {
                notes +=
                    "already defined there: " + detail::node_line(snap_, snap_.row_node(other)) +
                    "\n";
            }
        }
        if (kept != 0) {
            notes += "kept as they are: " + std::to_string(kept) + "\n";
        }
        notes += detail::left_lines(snap_, uses_) + detail::stays_lines(snap_, keys_.stays) +
                 detail::elsewhere_lines(snap_, elsewhere_);
        if (blocked && p_.apply) {
            f.status = "refused";
            f.summary = target_ + ": " + reason(open, pending) + "; nothing was written";
            f.body = "proven sites: " + std::to_string(proven_) + "\n" + notes;
            offer(f, open);
            if (env_.host != nullptr) {
                env_.host->audit(
                    "tool=rename target=" + target_ +
                    " apply=true result=refused unproven=" + std::to_string(open.size()));
            }
            return f;
        }
        detail::WriteRequest request;
        request.tool = "rename";
        request.target = target_;
        request.apply = p_.apply;
        request.again = again();
        request.notes = std::move(notes);
        for (auto& [file, edits] : edits_of(open)) {
            request.files.push_back({file, texts_.at(file), std::move(edits)});
        }
        f = detail::commit(env_, request);
        if (blocked && f.status == "preview") {
            f.summary += "; " + reason(open, pending) + ", so apply is refused";
            f.next.clear();
            offer(f, open);
        }
        return f;
    }

private:
    /// Every site with its text checked. False: a file drifted, `f` says so.
    bool collect(render::Frame& f) {
        std::map<std::pair<std::uint32_t, std::uint32_t>, Site> found;
        family_ = indexer::name_family(snap_, node_, detail::name_scan(env_, scan_limit));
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
            }
        }
        for (const auto& s :
             indexer::family_sites(snap_, family_, detail::name_scan(env_, scan_limit))) {
            const auto* text = text_of(s.file, f);
            if (text == nullptr) {
                return false;
            }
            const auto at = indexer::identifier_in(*text, {s.begin, s.end}, old_name_);
            if (std::string_view(*text).substr(at.begin, at.end - at.begin) != old_name_) {
                if (indexer::says_otherwise(snap_, family_, s, *text) &&
                    !p_.keep.covers(snap_.files()[s.file]->path, s.line + 1)) {
                    otherwise_.push_back(
                        {s.file, s.begin, s.end, s.line, detail::line_at(*text, s.begin)});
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
        // Who says what the unproven ones are is told of every one.
        const bool all = p_.allow_heuristic || !p_.keep.empty();
        auto scan = detail::name_scan_to_write(env_, all ? std::numeric_limits<std::size_t>::max()
                                                         : scan_limit);
        scan.again = true;
        uses_ = indexer::family_uses(snap_, family_, scan);
        indexer::drop_explained(snap_, node_, uses_.aliases);
        auto accessors = detail::accessors_to_edit(
            snap_, family_, uses_, p_.keep, [&](std::uint32_t file) { return text_of(file, f); });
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
        for (const auto& use : uses_.unexplained) {
            found.try_emplace({use.file, use.begin}, Site{use.file, use.begin, use.line + 1,
                                                          Site::Kind::unexplained, use.code});
        }
        for (const auto& use : uses_.again) {
            found.try_emplace({use.file, use.begin}, Site{use.file, use.begin, use.line + 1,
                                                          Site::Kind::definition, use.code});
        }
        for (indexer::SharedWords shared(snap_); auto& [place, site] : found) {
            const auto* text = text_of(site.file, f);
            if (text == nullptr) {
                return false;
            }
            if (site.kind == Site::Kind::candidate) {
                site.code = detail::line_at(*text, site.begin);
            }
            if (detail::spells_another(snap_, shared, site.file, site.begin, old_name_)) {
                if (!p_.keep.covers(snap_.files()[site.file]->path, site.line)) {
                    otherwise_.push_back({site.file, site.begin, site.begin, site.line - 1,
                                          detail::line_at(*text, site.begin)});
                }
                continue;
            }
            sites_.push_back(std::move(site));
        }
        return true;
    }

    /// Moves the names that files hand it out by along with who takes it from them.
    bool hand_out(render::Frame& f) {
        auto keys = detail::follow_hand_outs(
            snap_, node_, p_.allow_heuristic, p_.keep, detail::name_scan(env_, scan_limit),
            [&](std::uint32_t file) { return text_of(file, f); }, sites_);
        if (!keys) {
            return false;
        }
        keys_ = std::move(*keys);
        std::erase_if(uses_.quoted, [&](const indexer::NameUse& use) { // `exports['open']`
            return keys_.along.contains({use.file, use.begin});
        });
        elsewhere_ = detail::leave_proven_elsewhere(snap_, old_name_, p_.keep, sites_);
        proven_ = std::ranges::count(sites_, Site::Kind::proven, &Site::kind);
        return true;
    }

    const std::string* text_of(std::uint32_t file, render::Frame& f) {
        auto it = texts_.find(file);
        if (it == texts_.end()) {
            auto text = detail::fresh_text(env_, file, f);
            if (!text) {
                return nullptr;
            }
            it = texts_.emplace(file, std::move(*text)).first;
        }
        return &it->second;
    }

    /// By file. A plan has a copy of the text too, which no place may ask for: that is the file's
    /// length for each of them.
    std::map<std::uint32_t, std::vector<edit::TextEdit>> edits_of(const detail::OpenSites& open) {
        std::map<std::uint32_t, std::vector<edit::TextEdit>> out;
        detail::OpenSites renamed;
        std::vector<indexer::SitePlace> places;
        for (const Site& s : sites_) {
            const bool wanted = s.kind == Site::Kind::proven ||
                                (p_.allow_heuristic && std::ranges::binary_search(open, &s));
            if (!wanted) {
                continue;
            }
            renamed.push_back(&s);
            places.push_back({s.file, s.begin});
        }
        // Read to the end, whatever the search took: these are the edits themselves.
        auto scan = detail::name_scan(env_, scan_limit);
        scan.expired = [this] { return env_.deadline.stop().stop_requested(); };
        const auto spelled = indexer::renamed_spellings(snap_, node_, places, p_.new_name, scan);
        for (std::size_t i = 0; i < renamed.size(); ++i) {
            const Site& s = *renamed[i];
            out[s.file].push_back(detail::name_edit(
                snap_.files()[s.file]->path, texts_.at(s.file), s.begin, old_name_,
                keys_.along.contains({s.file, s.begin}) ? p_.new_name : spelled[i]));
        }
        return out;
    }

    std::string reason(const detail::OpenSites& open, std::size_t pending) const {
        if (!accessors_.empty()) {
            return detail::accessor_reason(accessors_.size());
        }
        if (!otherwise_.empty()) {
            return detail::otherwise_reason(otherwise_.size());
        }
        std::string out;
        if (!p_.allow_heuristic) {
            out = detail::open_reason(open, uses_.more);
            if (const auto base = detail::outside_reason(snap_, family_); !base.empty()) {
                out += (out.empty() ? "" : " and ") + base;
            }
        }
        if (!out.empty()) {
            return out;
        }
        return pending != 0 ? std::to_string(pending) + " files are not indexed yet"
                            : "the search for other uses of the name did not finish";
    }

    std::string unproven(const detail::OpenSites& open) const {
        return open.empty()
                   ? std::string()
                   : detail::open_site_lines(snap_, open) +
                         "fix: read those lines; list the ones that mean something else in keep "
                         "(\"path:line\", or a file or directory for all in it), then "
                         "allow_heuristic:true renames the rest with the proven ones\n";
    }

    /// What was not looked at, and how to go on: allow_heuristic does not pass it.
    std::string not_read(std::size_t pending) const {
        std::string out;
        if (pending != 0) {
            out += std::to_string(pending) + " files are not indexed yet and may use the name\n" +
                   "fix: settle, then ask again\n";
        }
        if (uses_.more) {
            out += "the search for other uses stopped early: there may be more\n"
                   "fix: with keep or allow_heuristic it goes to the end\n";
        }
        if (!uses_.complete) {
            out +=
                "the search for other uses stopped early: " + core::counted(uses_.unread, "file") +
                " not read to the end\nfix: ask again: the search goes on where it stopped\n";
        }
        return out;
    }

    /// This call as a preview, naming the symbol by handle.
    render::Call again() const {
        return env_.call.without("apply").with("handle",
                                               render::quote(indexer::symbol_handle(snap_, row_)));
    }

    /// What gets past a refusal: settle, rename the unproven too or search on, or keep them.
    void offer(render::Frame& f, const detail::OpenSites& open) const {
        constexpr std::size_t few = 12;
        if (snap_.status().pending != 0) {
            f.next.push_back({"settle", {}});
        }
        if (accessors_.empty() && otherwise_.empty()) { // those `keep` alone passes
            const bool guess =
                p_.allow_heuristic || !open.empty() || !family_.outside.empty(); // else ask again
            f.next.push_back(guess ? again().with("allow_heuristic", "true") : again());
        }
        const auto unproven = p_.allow_heuristic ? detail::OpenSites{} : open;
        const auto listed = unproven.size() + accessors_.size() + otherwise_.size();
        if (listed != 0 && listed <= few) {
            const auto places = detail::places_to_keep(snap_, unproven, {&accessors_, &otherwise_});
            f.next.push_back(again().with("keep", p_.keep.json(places)));
        }
    }

    const ToolEnv& env_;
    const indexer::IndexSnapshot& snap_;
    const RenameParams& p_;
    indexer::Row row_;
    std::uint32_t node_;
    indexer::NameFamily family_;
    std::string old_name_;
    std::string target_;
    std::map<std::uint32_t, std::string> texts_;
    indexer::NameUses uses_;
    std::vector<Site> sites_;     // by file, then offset
    std::vector<Site> elsewhere_; // that are another's, whoever took them for ours
    std::vector<indexer::NameUse> accessors_;
    std::vector<indexer::NameUse> otherwise_; // says_otherwise()
    detail::RenamedKeys keys_;
    std::ptrdiff_t proven_ = 0;
};

/// Whether `rows` are one symbol: a C/C++ function's declarations, the definitions a type is
/// written in. One that only may be is too: the rename lists it.
bool are_one(const ToolEnv& env, const std::vector<indexer::Row>& rows) {
    const auto& snap = *env.snap;
    auto nodes = snap.graph().entity(snap.row_node(rows.front()));
    const auto known = [&](indexer::Row r) {
        return std::ranges::find(nodes, snap.row_node(r)) != nodes.end();
    };
    if (!std::ranges::all_of(rows, known)) {
        for (const auto& part :
             indexer::other_parts(snap, rows.front(), detail::name_scan(env, scan_limit))) {
            nodes.push_back(snap.row_node(part.row));
        }
    }
    return std::ranges::all_of(rows, known);
}

render::Frame rename(const ToolEnv& env, const RenameParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    // A type and the constructors called what it is are one symbol.
    auto named = detail::lookup(snap, p.spec);
    if (detail::asks_for_other_side(env, p.spec, named, f)) {
        return f;
    }
    std::ranges::transform(named, named.begin(),
                           [&](indexer::Row r) { return indexer::name_owner(snap, r); });
    const bool one = !named.empty() && are_one(env, named);
    const auto row = one ? std::optional(named.front()) : detail::one_to_write(env, p.spec, f);
    if (!row) {
        return f;
    }
    const auto& t = snap.symbols();
    const std::string old_name(t.name(*row));
    if (!identifier(p.new_name) || p.new_name == old_name) {
        throw BadArgument("rename", "new_name \"" + p.new_name + "\" is not a new identifier",
                          "pass a valid identifier different from \"" + old_name + "\"");
    }
    if (t.kind[*row] == analysis::graph::NodeKind::route) {
        f.status = "refused";
        f.summary = old_name + " is a route: its name is a method and a path, no identifier; "
                               "nothing was written";
        f.body = "fix: edit the path where the route is registered\n";
        return f;
    }
    if (detail::refuse_unnamed(snap, *row, f)) {
        return f;
    }
    const auto& facts = snap.files()[snap.row_file(*row)]->extracted->surface();
    if (std::ranges::binary_search(analysis::extract::titled_tests(facts), snap.row_def(*row))) {
        f.status = "refused";
        f.summary = old_name + " is a test, and its name the title it is written with, which no "
                               "code uses; nothing was written";
        f.body = "fix: edit the title where the test stands\n";
        return f;
    }
    if (old_name.ends_with('=') && identifier(old_name.substr(0, old_name.size() - 1))) {
        f.status = "refused";
        f.summary = old_name + " is what an assignment calls (`x." +
                    old_name.substr(0, old_name.size() - 1) +
                    " = 1`), which never writes that name; nothing was written";
        f.body = "fix: edit the definition and what `relations` lists as its callers\n";
        return f;
    }
    return Renaming(env, p, *row).run();
}

} // namespace

ToolSpec rename_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "rename",
        .description = "Renames a symbol at its definition and at every use proved to be of it, a "
                       "method with its overrides. A use that is not proven stops it and is "
                       "listed: `keep` leaves it, "
                       "allow_heuristic renames it. Returns the diff, and writes it only with "
                       "apply:true. Refuses an edit that adds a parse error.",
        .arguments = {detail::handle_argument(), arg::required(arg::text("new_name", {}, max_name)),
                      detail::heuristic_argument("Also rename the uses not proven"),
                      detail::keep_argument(), detail::apply_argument()},
        .read_only = false,
        .destructive = true,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    RenameParams p;
                    p.spec = args.text("handle");
                    p.new_name = args.text("new_name");
                    p.allow_heuristic = args.flag("allow_heuristic");
                    p.keep = detail::Keep(args.list("keep"));
                    p.apply = args.flag("apply");
                    return rename(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
