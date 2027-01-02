#include "mcp/tools/rename_taken.hpp"

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/core/count.hpp"
#include "engine/index/fixed_names.hpp"
#include "engine/index/queries.hpp"
#include "engine/render/uses.hpp"
#include "index/mutation_safety.hpp"
#include "index/side_by_side.hpp"
#include "index/taken_beside.hpp"
#include "index/taken_names.hpp"
#include "mcp/tools/rename_modules.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

using indexer::NameUse;
using indexer::TakenBeside;

constexpr std::size_t listed = 60;

/// A definition of the new name, as a line of a list.
NameUse as_use(const indexer::IndexSnapshot& snap, const TakenBeside& taken) {
    const auto file = snap.row_file(taken.row);
    const auto& defs = snap.files()[file]->extracted->surface().defs;
    const auto& name = defs.name_range[snap.row_def(taken.row)];
    const auto v = indexer::view(snap, snap.row_node(taken.row));
    return {.file = file,
            .begin = name.bytes.begin,
            .end = name.bytes.end,
            .line = name.start_line,
            .code = v.kind + " " + v.name +
                    (taken.where == TakenBeside::Where::above   ? ", which this one would override"
                     : taken.where == TakenBeside::Where::below ? ", which would override this one"
                                                                : "")};
}

/// Whether a line of `keep` by itself says of what stands there that this is meant.
bool is_meant(const ToolEnv& env, const RenameParams& params, const NameUse& use) {
    return params.keep.names(env.snap->files()[use.file]->path, use.line + 1);
}

/// Takes out of `uses` those on the lines of `others`.
void drop(std::vector<NameUse>& uses, const std::vector<NameUse>& others) {
    const auto place = [](const NameUse& use) { return std::pair(use.file, use.line); };
    std::erase_if(uses, [&](const NameUse& use) {
        return std::ranges::find(others, place(use), place) != others.end();
    });
}

/// Adds those of `more` whose lines are not among `uses`, and puts all in order.
void add(const indexer::IndexSnapshot& snap, std::vector<NameUse>& uses,
         std::vector<NameUse> more) {
    drop(more, uses);
    std::ranges::move(more, std::back_inserter(uses));
    std::ranges::stable_sort(uses, {}, [&](const NameUse& use) {
        return std::pair(std::string_view(snap.files()[use.file]->path), use.line);
    });
}

std::string list(const ToolEnv& env, const std::vector<NameUse>& uses, const std::string& title,
                 std::string_view fix) {
    return uses.empty() ? std::string()
                        : title + " (" + std::to_string(uses.size()) + "):\n" +
                              render::use_lines(*env.snap, uses, listed) + std::string(fix);
}

std::string unread_lines(const ToolEnv& env, const std::vector<std::uint32_t>& unread,
                         const std::string& new_name) {
    if (unread.empty()) {
        return {};
    }
    std::string out = "not read for a `" + new_name +
                      "` of its own, in time or since it changed (" +
                      core::counted(unread.size(), "file") + "):\n";
    for (std::size_t i = 0; i < std::min(unread.size(), listed); ++i) {
        out += "- " + env.snap->files()[unread[i]]->path + "\n";
    }
    if (unread.size() > listed) {
        out += "- +" + std::to_string(unread.size() - listed) + " more\n";
    }
    return out + "fix: settle, then ask again; or look for one there, and list the file in keep\n";
}

/// The nodes of `family`, each by the definition that says how much it takes. In Elixir that is its
/// head, `def load(x, y \\ 1)`, whichever clause of it was asked about.
std::vector<std::uint32_t> heads_of(const indexer::IndexSnapshot& snap,
                                    const indexer::NameFamily& family) {
    auto out = family.nodes;
    const auto& t = snap.symbols();
    const auto row = [&](std::uint32_t node) { return snap.graph().ref(node).row; };
    if (!analysis::extract::named_by_arity(t.language(row(out.front())))) {
        return out;
    }
    const auto takes = [&](std::uint32_t node) {
        return analysis::extract::takes_of(
            snap.files()[snap.row_file(row(node))]->extracted->surface(), snap.row_def(row(node)));
    };
    for (auto& node : out) {
        for (const auto part : family.together) {
            const auto own = takes(node);
            const auto its = takes(part);
            if (own && its && its->most == own->most && its->least < own->least &&
                t.parent[row(part)] == t.parent[row(node)]) {
                node = part;
            }
        }
    }
    return out;
}

/// What becomes of the calls of two functions that may stand side by side by one name, the one that
/// says the most last.
enum class Calls : std::uint8_t {
    stay,       // none passes what both can take
    unknown,    // nobody can tell by what the two are
    may_move,   // some may
    type_first, // Rust's: of a method of a trait and one that the type has itself, that one runs
};

Calls calls_beside(const indexer::IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                   const TakenBeside& taken) {
    constexpr unsigned most = 32; // that anybody passes
    const auto defined = [&](indexer::Row row) {
        return indexer::DefinedIn{&snap.files()[snap.row_file(row)]->extracted->surface(),
                                  snap.row_def(row)};
    };
    // An extension of C# has what it extends among those that it takes.
    const auto plain = [](const indexer::DefinedIn& of) {
        return analysis::extract::callable(of.facts->defs.kind[of.def]) &&
               (of.facts->defs.modifiers[of.def] & analysis::extract::modifier::receiver) == 0;
    };
    const auto other = defined(taken.row);
    bool unknown = false;
    for (const auto node : nodes) {
        const auto own = defined(snap.graph().ref(node).row);
        if (!plain(own) || !plain(other) ||
            indexer::side_by_side(own, other) != indexer::SideBySide::perhaps) {
            unknown = true;
        } else if (own.facts->language == "rust") { // of two traits the compiler asks which
            if (own.facts->receiver_of(own.def).empty() !=
                other.facts->receiver_of(other.def).empty()) {
                return Calls::type_first;
            }
            unknown = true;
        } else if (std::ranges::any_of(std::views::iota(0U, most), [&](unsigned passed) {
                       return indexer::can_take(own, passed) && indexer::can_take(other, passed);
                   })) {
            return Calls::may_move;
        } else if (own.facts->language == "cpp" && taken.where != TakenBeside::Where::there) {
            unknown = true; // the one below hides the other, whatever that takes
        }
    }
    return unknown ? Calls::unknown : Calls::stay;
}

/// Under the list of `beside`: which of them a call may run from then on, and which none does, for
/// those of `others` that tell. And what to do, where there is one to look at.
std::string what_calls_run(const ToolEnv& env, std::span<const std::uint32_t> nodes,
                           const std::vector<TakenBeside>& others,
                           const std::vector<NameUse>& beside) {
    const auto& snap = *env.snap;
    std::map<Calls, std::vector<std::string>> by_calls;
    for (const NameUse& use : beside) {
        std::optional<Calls> most;
        for (const auto& each : others) {
            const auto its = as_use(snap, each);
            if (its.file == use.file && its.line == use.line) {
                most = std::max(most.value_or(Calls::stay), calls_beside(snap, nodes, each));
            }
        }
        by_calls[most.value_or(Calls::unknown)].push_back(snap.files()[use.file]->path + ":" +
                                                          std::to_string(use.line + 1));
    }
    std::string out;
    for (const auto& [calls, what] :
         {std::pair{Calls::type_first,
                    "what a type has itself wins over what a trait gives it, so a call on a value "
                    "may run the other of the two from then on: "},
          std::pair{Calls::may_move, "takes as many arguments, so a call may run the other of the "
                                     "two from then on: "},
          std::pair{Calls::stay, "takes another number of arguments, so no call changes: "}}) {
        constexpr std::size_t shown = 8;
        const auto& places = by_calls[calls];
        for (std::size_t i = 0; i < std::min(places.size(), shown); ++i) {
            out += (i == 0 ? what : ", ") + places[i];
        }
        out += places.size() > shown ? " +" + std::to_string(places.size() - shown) + " more" : "";
        out += places.empty() ? "" : "\n";
    }
    return by_calls[Calls::stay].size() == beside.size()
               ? out
               : out + "fix: read those: where one use could mean either, choose another name\n";
}

/// What `row` is called then: `class` by the new name `@class`.
std::string bare(const indexer::IndexSnapshot& snap, indexer::Row row, const RenameParams& params) {
    return std::string(indexer::rename_identity(snap.symbols().language(row), params.new_name));
}

/// What the name makes of the definition `row`, where that is more than how it is called.
TakenName made_by_name(const ToolEnv& env, const RenameParams& params, indexer::Row row,
                       std::span<const indexer::SitePlace> places, const indexer::NameScan& scan) {
    const auto& snap = *env.snap;
    TakenName out;
    for (auto& made : indexer::new_name(snap, row, bare(snap, row, params), places, scan)) {
        const bool itself = made.uses.empty();
        if (itself) {
            made.uses.push_back(as_use(snap, {.row = row}));
        }
        const auto what = "`" + params.new_name + "` " + made.why;
        auto left = made.uses;
        if (made.may_be_meant) {
            std::erase_if(left, [&](const NameUse& use) { return is_meant(env, params, use); });
        }
        if (left.empty()) {
            out.lines += list(env, made.uses, what + ", as keep says that it may", "");
            continue;
        }
        const std::string keep = itself
                                     ? ". The line of the definition in keep, \"path:line\", says "
                                       "that this is meant"
                                     : ", and list them in keep, \"path:line\"";
        out.reason = out.reason.empty() ? what : out.reason;
        out.lines += list(env, left, what,
                          "fix: " + made.fix + (made.may_be_meant ? keep : std::string()) + "\n");
    }
    return out;
}

} // namespace

TakenName taken_name(const ToolEnv& env, const RenameParams& params,
                     const indexer::NameFamily& family,
                     std::span<const indexer::SitePlace> places) {
    const auto& snap = *env.snap;
    const auto nodes = heads_of(snap, family);
    // To the end, as the edits: it reads no other files than they do. With what the search left of
    // the time, which is nothing for a name in thousands of files, each call would leave the same
    // ones and say to ask again.
    const auto scan = name_scan_to_the_end(env, listed);
    const auto row = snap.graph().ref(family.nodes.front()).row;
    const auto name = bare(snap, row, params);
    const auto kind =
        snap.files()[snap.row_file(row)]->extracted->surface().defs.kind[snap.row_def(row)];
    // Of a module of Elixir each place was read for that already (rename_modules.hpp).
    const bool told =
        snap.symbols().language(row) == "elixir" && analysis::extract::owns_members(kind);
    auto found = indexer::taken_names(snap, nodes.front(),
                                      told ? std::span<const indexer::SitePlace>{} : places, name,
                                      scan, std::span(nodes).subspan(1));
    auto others = indexer::taken_beside(snap, nodes, name);
    std::erase_if(found.elsewhere, [&](const TakenBeside& each) {
        return std::ranges::find(others, each.row, &TakenBeside::row) != others.end();
    });
    others.insert(others.end(), found.elsewhere.begin(), found.elsewhere.end());
    std::vector<NameUse> hidden;
    std::vector<NameUse> beside;
    for (const auto& each : others) {
        (each.one ? hidden : beside).push_back(as_use(snap, each));
    }
    add(snap, found.declared, std::move(hidden));
    add(snap, found.beside, std::move(beside));
    drop(found.beside, found.declared);
    std::vector<NameUse> meant;
    for (auto* uses : {&found.declared, &found.beside}) {
        std::erase_if(*uses, [&](const NameUse& use) {
            const bool said = is_meant(env, params, use);
            if (said) {
                meant.push_back(use);
            }
            return said;
        });
    }
    std::erase_if(found.unread, [&](std::uint32_t file) {
        return params.keep.covers(snap.files()[file]->path, 0);
    });
    const auto made = made_by_name(env, params, row, places, scan);
    const auto title = "`" + name + "` is something else there too";
    std::string reason = made.reason;
    if (reason.empty() && !found.declared.empty()) {
        reason = hidden_reason(found.declared.size(), name);
    } else if (reason.empty() && found.more) { // `keep` has all that anybody was told of
        reason = "`" + name + "` is something else at more places than an answer lists";
    }
    const bool ask_again = reason.empty() && !found.unread.empty();
    if (ask_again) {
        reason = core::counted(found.unread.size(), "file") + " not read for a `" + name +
                 "` of its own";
    }
    return {.reason = std::move(reason),
            .ask_again = ask_again,
            .lines =
                made.lines +
                list(env, found.declared, title + ", and one of them hides the other",
                     "fix: choose another name, or rename those first. The line of one in keep, "
                     "\"path:line\", says that this is meant\n") +
                (found.more ? title + ", at more places than an answer lists\nfix: choose another "
                                      "name: keep passes none that nobody was told of\n"
                            : std::string()) +
                list(env, meant, title + ", as keep says that it may be", "") +
                list(env, found.beside, title + ", and may stand beside it",
                     what_calls_run(env, nodes, others, found.beside)) +
                (found.more_beside ? title + ", and may stand beside it at more places than an "
                                             "answer lists\n"
                                   : std::string()) +
                unread_lines(env, found.unread, name)};
}

} // namespace ulsp::mcp::detail
