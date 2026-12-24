#include "engine/render/uses.hpp"

#include "engine/core/count.hpp"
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

} // namespace

std::string unexplained(const IndexSnapshot& snap, const indexer::NameUses& uses,
                        std::size_t shown) {
    const std::size_t n = uses.unexplained.size();
    const std::size_t imports = uses.aliases.size();
    const std::string aliases =
        imports == 0 ? ""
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
    return imports == 0 ? of_the_indexed(snap, "none found in the indexed files") : aliases;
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

std::size_t guesses_shown(std::size_t symbols) noexcept {
    constexpr std::size_t in_all = 20;
    return std::max<std::size_t>(1, in_all / std::max<std::size_t>(1, symbols));
}

std::string guesses(const IndexSnapshot& snap, const std::vector<indexer::QueryEdge>& may,
                    std::string_view indent, std::size_t shown) {
    if (may.empty() || shown == 0) {
        return {};
    }
    std::string out(indent);
    out += "uncertain (" + std::to_string(may.size()) + ", none proven):\n";
    for (std::size_t i = 0; i < may.size() && i < shown; ++i) {
        const auto v = indexer::view(snap, may[i].node);
        out.append(indent).append("- ").append(analysis::graph::to_string(may[i].kind));
        out += " " + v.kind + " " +
               (v.row ? v.name + " (" + v.path + ":" + std::to_string(v.line) + ") " +
                            indexer::symbol_handle(snap, *v.row)
                      : v.path) +
               provenance(may[i]) + "\n";
    }
    if (may.size() > shown) {
        out.append(indent).append("- +" + std::to_string(may.size() - shown) + " more\n");
    }
    return out;
}

void add_unexplained(Rendered& answer, const IndexSnapshot& snap,
                     const std::vector<indexer::Unproven>& zeroes, JsonOut out) {
    auto& doc = out.doc;
    const auto all = doc.array();
    const std::size_t shown = guesses_shown(zeroes.size());
    for (const auto& zero : zeroes) {
        const auto view = indexer::view(snap, zero.node);
        const std::string of = zeroes.size() == 1 ? ""
                                                  : " " + view.name + " (" + view.path + ":" +
                                                        std::to_string(view.line) + ")";
        answer.text += "unexplained" + of + ": " + unexplained(snap, zero.uses) + "\n" +
                       guesses(snap, zero.guesses, "", shown);
        const auto item = doc.object();
        doc.set(item, "symbol", node_json(doc, snap, zero.node));
        doc.set(item, "uses", list(doc, snap, zero.uses.unexplained));
        doc.set(item, "aliases", list(doc, snap, zero.uses.aliases));
        doc.set(item, "strings", list(doc, snap, zero.uses.quoted));
        doc.set(item, "more", doc.boolean(zero.uses.more));
        doc.set(item, "complete", doc.boolean(zero.uses.complete));
        doc.set(item, "unread_files", doc.integer(static_cast<std::int64_t>(zero.uses.unread)));
        const auto may = doc.array();
        for (std::size_t i = 0; i < zero.guesses.size() && i < shown; ++i) {
            doc.push(may, edge_json(doc, snap, zero.guesses[i].node, zero.guesses[i]));
        }
        doc.set(item, "guesses", may);
        doc.set(item, "total_guesses", doc.integer(static_cast<std::int64_t>(zero.guesses.size())));
        doc.push(all, item);
    }
    doc.set(out.data, "unexplained_uses", all);
}

} // namespace ulsp::render
