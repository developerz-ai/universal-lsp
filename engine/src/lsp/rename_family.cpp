#include "lsp/rename_family.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "engine/index/queries.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/ends.hpp"
#include "lsp/other_names.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/typed_kin.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

/// The methods of the index that are renamed with `symbol`, itself first; none where it has not
/// that one.
indexer::NameFamily family_of(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    if (!symbol.snap || symbol.row == kNoRow) {
        return {};
    }
    auto family = indexer::name_family(*symbol.snap, symbol.snap->row_node(symbol.row),
                                       name_scan(service, symbol, 0, stop));
    // A base that only may declare the method does not stop an editor: it would rename no
    // method of a class with a framework's base. The MCP tool, which can be told to go on, says so.
    const auto outside =
        std::ranges::find(family.outside, true, &indexer::NameFamily::Outside::said);
    if (outside != family.outside.end()) {
        const auto v = indexer::view(*symbol.snap, outside->node);
        refuse("rename of `" + symbol.name + "` refused: " + v.name + " (" + v.path + ":" +
                   std::to_string(v.line) + ") overrides a method of " +
                   (outside->base.empty() ? "a base" : "`" + outside->base + "`") +
                   " that is not indexed; nothing was changed",
               "keep the name, or use the MCP rename tool with allow_heuristic if no library "
               "declares it");
    }
    return family;
}

/// Whether `symbol`, which only its document has, says there that it is another's: by the word
/// `override`, in Rust by the trait of its `impl`.
bool says_it_overrides(const Symbol& symbol, const std::stop_token& stop) {
    const auto& facts = symbol.view->facts(stop);
    return (facts.defs.modifiers[symbol.def] & analysis::extract::modifier::override_) != 0 ||
           (facts.language == "rust" && !facts.receiver_of(symbol.def).empty() &&
            analysis::extract::callable(facts.defs.kind[symbol.def]));
}

/// While each of `typed`, all there is of a symbol, says that it overrides one, and nobody knows
/// which: `public override string ToString()` of C# is run by that name.
void refuse_unknown_base(const std::vector<Symbol>& typed, const std::stop_token& stop) {
    const auto overrides = [&](const Symbol& each) {
        return each.view && each.def != kNone && says_it_overrides(each, stop);
    };
    if (!typed.empty() && std::ranges::all_of(typed, overrides)) {
        refuse("rename of `" + typed.front().name +
                   "` refused: it overrides a method of a base that is not indexed; nothing was "
                   "changed",
               "keep the name, or edit it by hand if no library declares it");
    }
}

} // namespace

std::vector<Symbol> RenameFamily::all(Service& service, const std::stop_token& stop) const {
    std::vector<Symbol> out;
    if (symbol.row != kNoRow || typed.empty()) {
        out.push_back(symbol);
    }
    for (std::size_t i = 1; i < indexed.nodes.size(); ++i) {
        const auto row = symbol.snap->graph().ref(indexed.nodes[i]).row;
        out.push_back(symbol_for_row(service, symbol.folder, symbol.snap, row, true, stop));
    }
    out.insert(out.end(), typed.begin(), typed.end());
    return out;
}

RenameFamily rename_family(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    RenameFamily out{symbol, family_of(service, symbol, stop), {}};
    const bool fresh = !symbol.snap || symbol.row == kNoRow;
    const auto snap = !fresh          ? symbol.snap
                      : symbol.folder ? symbol.folder->snapshot(stop)
                                      : nullptr;
    if (!snap) {
        return out;
    }
    if (fresh) {
        out.typed.push_back(symbol);
    }
    // One that was typed may lead to others of the index, and those to more that were typed.
    for (;;) {
        TypedKin kin = typed_kin(service, snap, out.all(service, stop), stop);
        refuse_typed(symbol.name, kin.perhaps);
        std::vector<std::uint32_t> nodes;
        bool more = false;
        for (Symbol& each : kin.its) {
            if (each.row == kNoRow) {
                out.typed.push_back(std::move(each));
                continue;
            }
            nodes.push_back(snap->row_node(each.row));
            if (out.symbol.row == kNoRow) {
                out.symbol = std::move(each);
                out.indexed = family_of(service, out.symbol, stop);
                more = true;
            }
        }
        if (!nodes.empty()) {
            more |= indexer::take_in(*snap, out.indexed, nodes,
                                     name_scan(service, out.symbol, 0, stop));
        }
        if (!more) {
            if (out.symbol.row == kNoRow) {
                refuse_unknown_base(out.typed, stop);
            }
            return out;
        }
    }
}

namespace {

/// The names of `type` and of each that is built on it in its folder.
std::set<std::string> names_from(Service& service, const Symbol& type,
                                 const std::stop_token& stop) {
    std::set<std::string> out;
    std::set<EndKey> seen;
    std::vector<Symbol> open{type};
    while (!open.empty()) {
        const Symbol from = std::move(open.back());
        open.pop_back();
        if (seen.insert(key_of(from)).second) {
            out.insert(from.name);
            std::ranges::move(built_on(service, from, stop), std::back_inserter(open));
        }
    }
    return out;
}

/// What the module of an import calls what the file calls `name`.
std::string name_there(const FileFacts& facts, std::string_view name) {
    const auto& imports = facts.imports;
    for (std::size_t i = 0; i < std::min(imports.bound_names.size(), imports.exported_names.size());
         ++i) {
        const auto there = facts.str(imports.exported_names[i]);
        if (facts.str(imports.bound_names[i]) == name && !there.empty()) {
            return std::string(there);
        }
    }
    return std::string(name);
}

} // namespace

FarKin::FarKin(Service& service, const std::vector<Symbol>& renamed,
               const indexer::SnapshotPtr& snap, std::stop_token stop)
    : service_(service), stop_(std::move(stop)), places_(service) {
    for (const Symbol& each : renamed) {
        if (const auto def = def_of(service_, places_, snap, each, stop_); def && def->owner) {
            types_.merge(names_from(service_, *def->owner, stop_));
            bases_.merge(beyond(*def->owner));
        }
    }
}

std::set<std::string> FarKin::beyond(const Symbol& type) {
    std::set<std::string> out;
    std::set<EndKey> seen;
    std::vector<Symbol> open{type};
    while (!open.empty()) {
        const Symbol from = std::move(open.back());
        open.pop_back();
        const auto at =
            seen.insert(key_of(from)).second ? place(places_, from, stop_) : std::nullopt;
        if (!at || at->facts == nullptr || at->def == kNone) {
            continue;
        }
        std::set<std::string_view> said;
        const auto& refs = at->facts->refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] == analysis::extract::RefContext::inherit &&
                refs.enclosing[r] == at->def) {
                said.insert(at->facts->written(r));
            }
        }
        for (Symbol& base : bases_of(service_, from, stop_)) {
            for (const auto name : names_in(*at->facts, base.name)) {
                said.erase(name);
            }
            open.push_back(std::move(base));
        }
        for (const auto name : said) {
            out.insert(name_there(*at->facts, name));
        }
    }
    return out;
}

bool FarKin::meets(const indexer::SnapshotPtr& snap, const Symbol& other) {
    const auto def = def_of(service_, places_, snap, other, stop_);
    if (!def || !def->owner) {
        return false;
    }
    const auto among = [](const std::set<std::string>& some, const std::set<std::string>& names) {
        return std::ranges::any_of(some,
                                   [&](const std::string& each) { return names.contains(each); });
    };
    return among(beyond(*def->owner), types_) ||
           (!bases_.empty() && among(bases_, names_from(service_, *def->owner, stop_)));
}

std::vector<std::string> FarKin::in(const FolderPtr& folder, const indexer::SnapshotPtr& snap,
                                    std::string_view language, const std::string& name) {
    std::vector<std::string> out;
    if (types_.empty()) {
        return out; // no members
    }
    std::vector<Symbol> named;
    for (const auto& document : unsaved_documents(service_, folder, *snap, language)) {
        for (const auto def : document.view->declared(stop_).called(name)) {
            Symbol typed =
                asked_of(service_, folder, snap, document, stop_).symbol(def, true, name);
            if (typed.row == kNoRow) {
                named.push_back(std::move(typed));
            }
        }
    }
    for_same_name_rows(*snap, name, language, [&](Row row) {
        named.push_back(symbol_for_row(service_, folder, snap, row, true, stop_));
        return true;
    });
    for (const Symbol& each : named) {
        const auto at = meets(snap, each) ? place(places_, each, stop_) : std::nullopt;
        if (at) {
            out.push_back(line_in(at->text, at->name.begin));
        }
    }
    return out;
}

} // namespace ulsp::lsp::detail
