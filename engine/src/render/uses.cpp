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

/// What code writes of the name, for unexplained().
std::string spelled(const IndexSnapshot& snap, const indexer::NameUses& uses, std::size_t shown) {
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

/// `Port.step (src/port.ts:3)`, and how many more it overrides.
std::string named(const IndexSnapshot& snap, const std::vector<std::uint32_t>& overridden) {
    const auto v = indexer::view(snap, overridden.front());
    return v.name + " (" + v.path + ":" + std::to_string(v.line) + ")" +
           (overridden.size() == 1 ? ""
                                   : " and " + std::to_string(overridden.size() - 1) + " more");
}

/// What may run it by the name of a method it overrides; "" when nothing does.
std::string through(const IndexSnapshot& snap, const indexer::NameUses& uses) {
    if (uses.overrides_unseen) {
        return "it overrides a method that is not indexed, and may be called through that";
    }
    return uses.through == 0
               ? ""
               : core::counted(uses.through, "user") + " of " + named(snap, uses.overridden) +
                     ", which it overrides, may call it";
}

} // namespace

std::string unexplained(const IndexSnapshot& snap, const indexer::NameUses& uses,
                        std::size_t shown) {
    const std::string base = through(snap, uses);
    if (base.empty()) {
        return spelled(snap, uses, shown);
    }
    const bool nothing = uses.unnamed() && uses.quoted.empty() && uses.complete;
    return nothing ? of_the_indexed(snap, base) : spelled(snap, uses, shown) + "; " + base;
}

std::string overrides(const IndexSnapshot& snap, std::uint32_t node) {
    const auto overridden = indexer::overridden_by(snap, node);
    return overridden.empty()
               ? ""
               : "  overrides " + named(snap, overridden) + ": a call of that may run this one\n";
}

std::string not_looked_for(std::size_t names, bool other) {
    return names == 0 ? std::string()
                      : "unexplained: not looked for, for " + std::to_string(names) +
                            (other ? " other" : "") + " changed " + core::plural(names, "name") +
                            ": `relations` lists the uses no edge explains\n";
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

void add_unexplained(Rendered& answer, const IndexSnapshot& snap,
                     const std::vector<indexer::Unproven>& zeroes, JsonOut out) {
    auto& doc = out.doc;
    const auto all = doc.array();
    for (const auto& zero : zeroes) {
        const auto view = indexer::view(snap, zero.node);
        const std::string of = zeroes.size() == 1 ? ""
                                                  : " " + view.name + " (" + view.path + ":" +
                                                        std::to_string(view.line) + ")";
        answer.text += "unexplained" + of + ": " + unexplained(snap, zero.uses) + "\n";
        const auto item = doc.object();
        doc.set(item, "symbol", node_json(doc, snap, zero.node));
        doc.set(item, "uses", list(doc, snap, zero.uses.unexplained));
        doc.set(item, "aliases", list(doc, snap, zero.uses.aliases));
        doc.set(item, "strings", list(doc, snap, zero.uses.quoted));
        doc.set(item, "through_overridden",
                doc.integer(static_cast<std::int64_t>(zero.uses.through)));
        doc.set(item, "more", doc.boolean(zero.uses.more));
        doc.set(item, "complete", doc.boolean(zero.uses.complete));
        doc.set(item, "unread_files", doc.integer(static_cast<std::int64_t>(zero.uses.unread)));
        doc.push(all, item);
    }
    doc.set(out.data, "unexplained_uses", all);
}

} // namespace ulsp::render
