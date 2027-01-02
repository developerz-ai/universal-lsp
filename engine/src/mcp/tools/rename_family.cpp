#include "mcp/tools/rename_family.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/symbol_parts.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <cstddef>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::mcp::detail {
namespace {

constexpr std::size_t listed = 20;

/// "- line" of each of `count`, the first few.
template <class Line>
std::string list(std::string_view title, std::size_t count, const Line& line) {
    std::string out = std::string(title) + " (" + std::to_string(count) + "):\n";
    for (std::size_t i = 0; i < std::min(count, listed); ++i) {
        out += "- " + line(i) + "\n";
    }
    return count <= listed ? out : out + "- +" + std::to_string(count - listed) + " more\n";
}

using Outside = indexer::NameFamily::Outside;

/// `` `Port`, a base of Fake.step (src/fake.ts:3) ``.
std::string base_of(const indexer::IndexSnapshot& snap, const Outside& each) {
    const auto v = indexer::view(snap, each.node);
    return (each.base.empty() ? "a base" : "`" + each.base + "`, a base") + " of " + v.name + " (" +
           v.path + ":" + std::to_string(v.line) + ")";
}

/// What all of the family are called.
std::string method_of(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family) {
    const auto row = snap.graph().ref(family.nodes.front()).row;
    return "`" + std::string(snap.symbols().name(row)) + "`";
}

} // namespace

std::string renamed_with_it(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                            std::size_t proven) {
    const auto lines = [&](std::string_view title, std::size_t from, std::size_t to) {
        return from >= to ? std::string() : list(title, to - from, [&](std::size_t i) {
            return node_line(snap, family.nodes[from + i]);
        });
    };
    using analysis::graph::EdgeKind;
    const auto& g = snap.graph();
    const auto language = snap.symbols().language(g.ref(family.nodes.front()).row);
    const bool overrides = (language != "c" && language != "cpp" && language != "elixir") ||
                           std::ranges::any_of(family.nodes, [&](std::uint32_t node) {
                               return !g.entity_out(node, EdgeKind::overrides).empty() ||
                                      !g.entity_in(node, EdgeKind::overrides).empty();
                           });
    return lines(overrides ? "renamed with it, one overrides the other"
                           : "renamed with it, one declares or calls the other by its name",
                 1, proven) +
           lines("renamed with it and with all their uses, though not proven to be the same",
                 proven, family.nodes.size());
}

std::string outside_lines(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                          bool blocked) {
    if (family.outside.empty()) {
        return {};
    }
    // Many of one family have one base: it is told once, with the first of them.
    std::vector<std::pair<const Outside*, std::size_t>> bases;
    for (const Outside& each : family.outside) {
        const auto same = std::ranges::find_if(bases, [&](const auto& base) {
            return !each.base.empty() && base.first->base == each.base &&
                   base.first->said == each.said;
        });
        if (same == bases.end()) {
            bases.emplace_back(&each, 0);
        } else {
            ++same->second;
        }
    }
    const auto line = [&](std::size_t i) {
        const auto& [each, others] = bases[i];
        return base_of(snap, *each) + (each->said ? ", which overrides it" : "") +
               (others == 0 ? "" : ", and of " + std::to_string(others) + " more of them");
    };
    const auto method = method_of(snap, family);
    return list("not indexed, and may declare " + method, bases.size(), line) +
           (blocked ? "fix: a library calls " + method +
                          " by the name such a base has for it. Where the base declares no " +
                          method + ", allow_heuristic:true renames it\n"
                    : "");
}

std::string outside_reason(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family) {
    return family.outside.empty()
               ? std::string()
               : base_of(snap, family.outside.front()) + ", is not indexed and " +
                     (family.outside.front().said ? "declares " : "may declare ") +
                     method_of(snap, family);
}

namespace {

/// The files that have a definition called `name`, ascending.
std::vector<std::uint32_t> defined_in(const indexer::IndexSnapshot& snap, const std::string& name) {
    std::set<std::uint32_t> out;
    for (const auto row : snap.exact(name)) {
        if (snap.symbols().name(row) == name) {
            out.insert(snap.row_file(row));
        }
    }
    return {out.begin(), out.end()};
}

/// Those among `uses` that `keep` does not name.
std::vector<std::uint32_t> open_definitions(const indexer::IndexSnapshot& snap,
                                            const std::string& name,
                                            const std::vector<indexer::NameUse>& uses,
                                            const Keep& keep) {
    std::set<std::pair<std::uint32_t, std::uint32_t>> open;
    for (const auto& use : uses) {
        if (!keep.covers(snap.files()[use.file]->path, use.line + 1)) {
            open.emplace(use.file, use.begin);
        }
    }
    std::vector<std::uint32_t> out;
    for (const auto row : snap.exact(name)) {
        const auto file = snap.row_file(row);
        const auto& defs = snap.files()[file]->extracted->surface().defs;
        const auto written = defs.name_range[snap.row_def(row)].bytes;
        const auto at = open.lower_bound({file, written.begin});
        if (snap.symbols().name(row) == name && at != open.end() && at->first == file &&
            at->second < written.end) {
            out.push_back(snap.row_node(row));
        }
    }
    return out;
}

} // namespace

indexer::NameUses uses_in_rounds(const ToolEnv& env, const RenameParams& params, std::uint32_t node,
                                 indexer::NameFamily& family, const indexer::NameScan& scan) {
    const auto& snap = *env.snap;
    const std::string name(snap.symbols().name(snap.graph().ref(node).row));
    const auto of_one = name_scan(env, rename_limit);
    const auto call =
        core::hash128(core::path_to_utf8(env.root) + '\n' + std::to_string(snap.status().epoch) +
                      ' ' + std::to_string(node) + params.keep.json());
    auto rounds = env.session == nullptr ? SessionState::Rounds{} : env.session->rounds_of(call);
    for (const auto& taken : rounds) {
        indexer::take_in(snap, family, taken, of_one);
    }
    const auto add = [&](std::vector<std::uint32_t> round) {
        rounds.push_back(std::move(round));
        if (env.session != nullptr) {
            env.session->note_rounds(call, rounds);
        }
    };
    const auto goes_on = [&](const indexer::NameUses& uses) {
        auto open = open_definitions(snap, name, uses.unexplained, params.keep);
        const bool more = indexer::take_in(snap, family, open, of_one);
        if (more) {
            add(std::move(open));
        }
        return more;
    };
    // What a round takes in is a definition of the name, so it reads the files that have one. Those
    // that only use it are as many more, and are read for the whole family, once it takes in no
    // more: that is the answer, and for what it alone finds the rounds go on.
    const auto files = defined_in(snap, name);
    const auto at_its_end = [&] { return !rounds.empty() && rounds.back().empty(); };
    auto of_files = scan;
    of_files.only = files;
    if (!at_its_end()) {
        of_files.expired = half_the_time(env); // such a scan begins anew in each call
    }
    while (true) {
        while (!at_its_end()) {
            const auto uses = indexer::family_uses(snap, family, of_files);
            if (of_files.expired()) {
                break; // and nothing is taken in of a file that was not judged to its end
            }
            if (!goes_on(uses)) {
                add({});
            }
        }
        auto uses = indexer::family_uses(snap, family, scan);
        if ((!uses.complete && env.deadline.passed()) || !goes_on(uses)) {
            return uses;
        }
    }
}

std::string renamed_all_the_same(const indexer::IndexSnapshot& snap,
                                 const DefinitionLines& definitions, const Keep& keep) {
    std::string out;
    for (const auto& [place, line] : definitions) {
        const auto& path = snap.files()[place.first]->path;
        if (line != kOwnLine && keep.covers(path, line)) {
            out += "- " + path + ":" + std::to_string(line) + "\n";
        }
    }
    return out.empty() ? out
                       : "renamed all the same, for what keep names there is a definition that "
                         "goes with this one:\n" +
                             out;
}

bool are_one(const ToolEnv& env, const std::vector<indexer::Row>& rows, std::size_t scan_limit) {
    const auto& snap = *env.snap;
    auto nodes = snap.graph().entity(snap.row_node(rows.front()));
    const auto known = [&](indexer::Row r) {
        return std::ranges::find(nodes, snap.row_node(r)) != nodes.end();
    };
    if (!std::ranges::all_of(rows, known)) {
        for (const auto& part :
             indexer::other_parts(snap, rows.front(), name_scan(env, scan_limit))) {
            nodes.push_back(snap.row_node(part.row));
        }
    }
    return std::ranges::all_of(rows, known);
}

} // namespace ulsp::mcp::detail
