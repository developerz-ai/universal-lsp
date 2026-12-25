#include "engine/render/uses.hpp"

#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/render/left_out.hpp"

#include <algorithm>

namespace ulsp::render {
namespace {

using indexer::IndexSnapshot;
using indexer::NameUse;

std::string place(const IndexSnapshot& snap, const NameUse& use) {
    return snap.files()[use.file]->path + ":" + std::to_string(use.line + 1);
}

std::string places(const IndexSnapshot& snap, const std::vector<NameUse>& uses, std::size_t shown) {
    std::string out;
    for (std::size_t i = 0; i < uses.size() && i < shown; ++i) {
        out += (i == 0 ? "" : ", ") + place(snap, uses[i]);
    }
    return uses.size() > shown ? out + ", +" + std::to_string(uses.size() - shown) + " more" : out;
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

/// `said`, which claims none, and the source the claim is not about.
std::string of_the_indexed(const IndexSnapshot& snap, std::string said) {
    if (const std::string left_out = left_out_note(snap.status()); !left_out.empty()) {
        said.append("; ").append(left_out);
    }
    return said;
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
    const std::size_t n = uses.unexplained.size();
    const std::size_t imports = uses.aliases.size();
    std::string aliases = imports == 0
                              ? ""
                              : std::to_string(imports) + (imports == 1 ? " import" : " imports") +
                                    " under another name: " + places(snap, uses.aliases, shown);
    if (n != 0) {
        return (uses.more || !uses.complete ? "at least " : "") + std::to_string(n) +
               (n == 1 ? " use" : " uses") +
               " of the name: " + places(snap, uses.unexplained, shown) +
               (imports == 0 ? "" : "; ") + aliases + (uses.complete ? "" : "; " + cut_short(uses));
    }
    if (!uses.complete) {
        return aliases + (imports == 0 ? "unknown, " : "; ") + cut_short(uses);
    }
    if (const std::size_t strings = uses.quoted.size(); strings != 0) {
        const std::string spell = std::to_string(strings) +
                                  (strings == 1 ? " string spells" : " strings spell") +
                                  " the name: " + places(snap, uses.quoted, shown);
        return imports == 0 ? of_the_indexed(snap, "none, but " + spell) : aliases + "; " + spell;
    }
    if (imports != 0) {
        return aliases;
    }
    return of_the_indexed(snap, (uses.guessed ? "no other use found in the indexed files"
                                              : "none found in the indexed files") +
                                    looked_in(uses.languages));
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
                            ", which it overrides, may call it";
}

} // namespace

std::string unexplained(const IndexSnapshot& snap, const indexer::NameUses& uses,
                        std::size_t shown) {
    const std::string base =
        uses.overrides_unseen
            ? "it overrides a method that is not indexed, and may be called through that"
            : through(snap, uses, uses.through - uses.through_guessed);
    if (base.empty()) {
        return spelled(snap, uses, shown);
    }
    const bool nothing = uses.unnamed() && uses.quoted.empty() && uses.complete;
    return nothing ? of_the_indexed(snap, base) : spelled(snap, uses, shown) + "; " + base;
}

std::string guessed_through(const IndexSnapshot& snap, const indexer::NameUses& uses) {
    return through(snap, uses, uses.through_guessed);
}

std::string overrides(const IndexSnapshot& snap, std::uint32_t node) {
    const auto overridden = indexer::overridden_by(snap, node);
    return overridden.empty()
               ? ""
               : "  overrides " + named(snap, overridden) + ": a call of that may run this one\n";
}

std::string not_looked_for(std::size_t names, bool other) {
    return names == 0 ? std::string()
                      : "unexplained: looked for in tests alone, for " + std::to_string(names) +
                            (other ? " other" : "") + " changed " + core::plural(names, "name") +
                            ": `relations` lists the other uses no edge explains\n";
}

std::string cut_short(const indexer::NameUses& uses) {
    if (uses.left) {
        return core::counted(uses.unread, "file") + " that may use the name " +
               core::plural(uses.unread, "was", "were") + " not read: `relations` reads all";
    }
    return "the deadline stopped the search for the name: " + core::counted(uses.unread, "file") +
           " " + core::plural(uses.unread, "was", "were") + " not read";
}

std::string use_lines(const IndexSnapshot& snap, const std::vector<NameUse>& uses,
                      std::size_t shown) {
    std::string out;
    for (std::size_t i = 0; i < uses.size() && i < shown; ++i) {
        out += "- " + place(snap, uses[i]) + "  " + uses[i].code + "\n";
    }
    return uses.size() > shown ? out + "- +" + std::to_string(uses.size() - shown) + " more\n"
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
        doc.set(item, "strings", list(doc, snap, each.uses.quoted));
        doc.set(item, "through_overridden",
                doc.integer(static_cast<std::int64_t>(each.uses.through)));
        doc.set(item, "more", doc.boolean(each.uses.more));
        doc.set(item, "complete", doc.boolean(each.uses.complete));
        doc.set(item, "unread_files", doc.integer(static_cast<std::int64_t>(each.uses.unread)));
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
