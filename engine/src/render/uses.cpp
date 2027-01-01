#include "engine/render/uses.hpp"

#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/render/left_out.hpp"

#include <algorithm>
#include <span>

namespace ulsp::render {
namespace {

using indexer::IndexSnapshot;
using indexer::NameUse;

std::string place(const IndexSnapshot& snap, const NameUse& use) {
    return snap.files()[use.file]->path + ":" + std::to_string(use.line + 1);
}

/// `uses`, sorted by place, by line: `x = load or load` is one to open.
std::vector<std::span<const NameUse>> by_line(const std::vector<NameUse>& uses) {
    std::vector<std::span<const NameUse>> out;
    for (std::size_t begin = 0; begin < uses.size();) {
        std::size_t end = begin + 1;
        while (end < uses.size() && uses[end].file == uses[begin].file &&
               uses[end].line == uses[begin].line) {
            ++end;
        }
        out.emplace_back(uses.data() + begin, end - begin);
        begin = end;
    }
    return out;
}

/// ` (2 uses)` of a line with more than one.
std::string on_the_line(std::size_t uses) {
    return uses < 2 ? std::string() : " (" + std::to_string(uses) + " uses)";
}

std::string places(const IndexSnapshot& snap, const std::vector<NameUse>& uses, std::size_t shown) {
    const auto lines = by_line(uses);
    std::string out;
    std::size_t told = 0;
    for (std::size_t i = 0; i < lines.size() && i < shown; ++i) {
        out += (i == 0 ? "" : ", ") + place(snap, lines[i].front()) + on_the_line(lines[i].size());
        told += lines[i].size();
    }
    return lines.size() > shown ? out + ", +" + std::to_string(uses.size() - told) + " more" : out;
}

rpc::MutVal list(rpc::MutDoc& doc, const IndexSnapshot& snap, const std::vector<NameUse>& uses) {
    const auto out = doc.array();
    for (const auto& use : uses) {
        const auto item = doc.object();
        doc.set(item, "path", doc.string(snap.files()[use.file]->path));
        doc.set(item, "line", doc.integer(use.line + 1));
        doc.set(item, "code", doc.string(use.code));
        doc.push(out, item);
    }
    return out;
}

/// ` of erb, html and ruby`: where files of other languages are indexed, and were not searched.
std::string looked_in(const std::vector<std::string>& languages) {
    std::string out;
    for (std::size_t i = 0; i < languages.size(); ++i) {
        out += (i == 0 ? " of " : i + 1 == languages.size() ? " and " : ", ") + languages[i];
    }
    return out;
}

/// What code writes of the name, for unexplained().
std::string spelled(const IndexSnapshot& snap, const indexer::NameUses& uses, std::size_t shown) {
    std::vector<std::string> told;
    const auto tell = [&](const std::vector<NameUse>& all, std::string_view one,
                          std::string_view many) {
        if (!all.empty()) {
            told.push_back(core::counted(all.size(), one, many) + ": " + places(snap, all, shown));
        }
    };
    tell(uses.unexplained, "use of the name", "uses of the name");
    if (!told.empty() && (uses.more || !uses.complete)) {
        told.front().insert(0, "at least ");
    }
    tell(uses.aliases, "import under another name", "imports under another name");
    tell(uses.elsewhere, "use by its name in another language",
         "uses by its name in another language");
    const bool open = !told.empty(); // else what is told is no use, or a proven one
    tell(uses.taken, "import or export of it", "imports or exports of it");
    if (uses.complete && uses.unexplained.empty()) {
        tell(uses.quoted, "string spells the name", "strings spell the name");
    }
    const bool whole = uses.complete && !uses.more;
    if (told.empty()) {
        return !whole ? "unknown, " + cut_short(uses)
                      : (uses.guessed ? "no other use found in the indexed files"
                                      : "none found in the indexed files") +
                            looked_in(uses.languages);
    }
    std::string out = open ? "" : whole ? "none, but " : "unknown, but ";
    for (std::size_t i = 0; i < told.size(); ++i) {
        out += (i == 0 ? "" : "; ") + told[i];
    }
    const bool said = whole || (uses.complete && !uses.unexplained.empty()); // "at least"
    return said ? out : out + "; " + cut_short(uses);
}

/// `Port.step (src/port.ts:3)`, and how many more it overrides.
std::string named(const IndexSnapshot& snap, const std::vector<std::uint32_t>& overridden) {
    const auto v = indexer::view(snap, overridden.front());
    return v.name + " (" + v.path + ":" + std::to_string(v.line) + ")" +
           (overridden.size() == 1 ? ""
                                   : " and " + std::to_string(overridden.size() - 1) + " more");
}

/// `4 users of Port.step (src/port.ts:3), which it overrides, may call it`; "" for none.
std::string through(const IndexSnapshot& snap, const indexer::NameUses& uses, std::size_t users) {
    return users == 0 ? ""
                      : core::counted(users, "user") + " of " + named(snap, uses.overridden) +
                            ", which it overrides" +
                            (uses.by_shape == uses.overridden.size() ? " by its shape" : "") +
                            ", may call it";
}

/// `; not read, and may use the name: web/app.js (minified, ...)`; "" for none.
std::string passed_over(const std::vector<indexer::UnreadFile>& files, std::size_t shown) {
    std::string out;
    for (std::size_t i = 0; i < files.size() && i < shown; ++i) {
        out += (i == 0 ? "; not read, and may use the name: " : ", ") + files[i].path + " (" +
               files[i].reason + ")";
    }
    return files.size() > shown ? out + ", +" + std::to_string(files.size() - shown) + " more"
                                : out;
}

} // namespace

std::string unexplained(const IndexSnapshot& snap, const indexer::NameUses& uses,
                        std::size_t shown) {
    std::string base =
        uses.overrides_unseen
            ? "it overrides a method that is not indexed, and may be called through that"
            : through(snap, uses, uses.through - uses.through_guessed);
    if (uses.implicit) {
        base = "code runs it without its name (as `a == b` does, or what starts a program), and "
               "that is "
               "not looked for" +
               (base.empty() ? "" : "; " + base);
    }
    const std::string unread = passed_over(uses.passed_over, shown);
    if (base.empty()) {
        return spelled(snap, uses, shown) + unread;
    }
    const bool nothing =
        uses.unnamed() && uses.taken.empty() && uses.quoted.empty() && uses.complete;
    return (nothing ? base : spelled(snap, uses, shown) + "; " + base) + unread;
}

std::string guessed_through(const IndexSnapshot& snap, const indexer::NameUses& uses) {
    return through(snap, uses, uses.through_guessed);
}

std::string overrides(const IndexSnapshot& snap, std::uint32_t node) {
    const auto overridden = indexer::overridden_by(snap, node);
    return overridden.empty() ? ""
                              : "  overrides " + named(snap, overridden) +
                                    (snap.symbols().kind[snap.graph().ref(node).row] ==
                                             analysis::graph::NodeKind::field
                                         ? ": a use of that may mean this one\n"
                                         : ": a call of that may run this one\n");
}

std::string not_looked_for(std::size_t names, bool other) {
    return names == 0 ? std::string()
                      : "unexplained: looked for in tests alone, for " + std::to_string(names) +
                            (other ? " other" : "") + " changed " + core::plural(names, "name") +
                            ": `relations` lists the other uses no edge explains\n";
}

std::string cut_short(const indexer::NameUses& uses) {
    std::string reason;
    if (uses.relationship_limited) {
        reason = "the override relationship search did not finish";
    }
    const auto add = [&](std::string_view text) {
        if (!reason.empty()) {
            reason += "; ";
        }
        reason += text;
    };
    if (uses.unread != 0 && uses.left) {
        add(core::counted(uses.unread, "file") + " that may use the name " +
            core::plural(uses.unread, "was", "were") + " not read: `relations` reads all");
    } else if (uses.unread != 0) {
        add("the deadline stopped the search for the name: " + core::counted(uses.unread, "file") +
            " " + core::plural(uses.unread, "was", "were") + " not read");
    } else if (uses.more) {
        add("the search for the name ended at its limit, with files left");
    }
    return reason.empty() ? "the search for the name did not finish" : reason;
}

std::string use_lines(const IndexSnapshot& snap, const std::vector<NameUse>& uses,
                      std::size_t shown) {
    const auto lines = by_line(uses);
    std::string out;
    std::size_t told = 0;
    for (std::size_t i = 0; i < lines.size() && i < shown; ++i) {
        const NameUse& use = lines[i].front();
        out += "- " + place(snap, use) + "  " + use.code + on_the_line(lines[i].size()) + "\n";
        told += lines[i].size();
    }
    return lines.size() > shown ? out + "- +" + std::to_string(uses.size() - told) + " more\n"
                                : out;
}

std::string uncertain_others(std::size_t count) {
    return "+" + std::to_string(count) + " uncertain other use" + (count == 1 ? "" : "s");
}

std::size_t guesses_shown(const std::vector<indexer::Unproven>& open) noexcept {
    constexpr std::size_t in_all = 20;
    const auto symbols = static_cast<std::size_t>(std::ranges::count_if(
        open, [](const indexer::Unproven& each) { return !each.guesses.empty(); }));
    return std::max<std::size_t>(1, in_all / std::max<std::size_t>(1, symbols));
}

std::string open_lines(const IndexSnapshot& snap, const indexer::Unproven& open,
                       const OpenStyle& style) {
    std::string out;
    const auto& may = open.guesses;
    if (!may.empty()) {
        const auto why = guessed_through(snap, open.uses);
        out.append(style.indent).append("uncertain").append(style.of);
        out += " (" + std::to_string(may.size()) + ", none proven" + (why.empty() ? "" : "; ") +
               why + "):\n";
        for (std::size_t i = 0; i < may.size() && i < style.guesses; ++i) {
            const auto v = indexer::view(snap, may[i].node);
            out.append(style.indent).append("- ").append(analysis::graph::to_string(may[i].kind));
            out += " " + v.kind + " " +
                   (v.row ? v.name + " (" + v.path + ":" + std::to_string(v.line) + ") " +
                                indexer::symbol_handle(snap, *v.row)
                          : v.path) +
                   provenance(may[i]) + "\n";
        }
        if (may.size() > style.guesses) {
            out.append(style.indent)
                .append("- +" + std::to_string(may.size() - style.guesses) + " more\n");
        }
    }
    out.append(style.indent).append("unexplained").append(style.of);
    return out + ": " + unexplained(snap, open.uses, style.places) + "\n";
}

void add_unexplained(Rendered& answer, const IndexSnapshot& snap,
                     const std::vector<indexer::Unproven>& open, JsonOut out) {
    auto& doc = out.doc;
    const auto all = doc.array();
    const std::size_t shown = guesses_shown(open);
    for (const auto& each : open) {
        const auto view = indexer::view(snap, each.node);
        const std::string of = open.size() == 1 ? ""
                                                : " " + view.name + " (" + view.path + ":" +
                                                      std::to_string(view.line) + ")";
        answer.text += open_lines(snap, each, {.of = of, .guesses = shown});
        const auto item = doc.object();
        doc.set(item, "symbol", node_json(doc, snap, each.node));
        doc.set(item, "uses", list(doc, snap, each.uses.unexplained));
        doc.set(item, "aliases", list(doc, snap, each.uses.aliases));
        doc.set(item, "elsewhere", list(doc, snap, each.uses.elsewhere));
        doc.set(item, "imports", list(doc, snap, each.uses.taken));
        doc.set(item, "strings", list(doc, snap, each.uses.quoted));
        doc.set(item, "through_overridden",
                doc.integer(static_cast<std::int64_t>(each.uses.through)));
        doc.set(item, "more", doc.boolean(each.uses.more));
        doc.set(item, "complete", doc.boolean(each.uses.complete));
        doc.set(item, "unread_files", doc.integer(static_cast<std::int64_t>(each.uses.unread)));
        const auto files = doc.array();
        for (const auto& file : each.uses.passed_over) {
            const auto one = doc.object();
            doc.set(one, "path", doc.string(file.path));
            doc.set(one, "reason", doc.string(file.reason));
            doc.push(files, one);
        }
        doc.set(item, "not_read", files);
        const auto may = doc.array();
        for (std::size_t i = 0; i < each.guesses.size() && i < shown; ++i) {
            doc.push(may, edge_json(doc, snap, each.guesses[i].node, each.guesses[i]));
        }
        doc.set(item, "guesses", may);
        doc.set(item, "total_guesses", doc.integer(static_cast<std::int64_t>(each.guesses.size())));
        doc.push(all, item);
    }
    doc.set(out.data, "unexplained_uses", all);
}

} // namespace ulsp::render
