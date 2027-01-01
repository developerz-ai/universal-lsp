#include "lsp/rename_taken.hpp"

#include "index/side_by_side.hpp"
#include "index/taken_beside.hpp"
#include "lsp/alike_defs.hpp"
#include "lsp/asked.hpp"
#include "lsp/ends.hpp"
#include "lsp/rename_local.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved_documents.hpp"

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::lsp::detail {
namespace {

/// Those that the index has, but for one that the editor shows no more.
void add_indexed(Service& service, const Symbol& symbol, const indexer::NameFamily& family,
                 const std::string& new_name, const std::stop_token& stop, Ends& out) {
    if (!symbol.snap || symbol.row == kNoRow || family.nodes.empty()) {
        return;
    }
    for (const auto& each : indexer::taken_beside(*symbol.snap, family.nodes, new_name)) {
        if (!each.one) {
            continue; // both may stand side by side
        }
        Symbol other = symbol_for_row(service, symbol.folder, symbol.snap, each.row, true, stop);
        if (!other.view || other.def != kNone) {
            out.add(std::move(other));
        }
    }
}

/// Those in the document of `symbol`, where that or one of them is typed and not saved.
void add_typed(Service& service, const Symbol& symbol, const std::string& new_name,
               const std::stop_token& stop, Ends& out) {
    if (!symbol.view || symbol.def == kNone) {
        return;
    }
    const auto called = symbol.view->declared(stop).called(new_name);
    if (called.empty()) {
        return;
    }
    const Asked ask(service, symbol.view, stop);
    for (const auto def : called) {
        Symbol other = ask.symbol(def, true, new_name);
        if ((symbol.row == kNoRow || other.row == kNoRow) &&
            indexer::hidden_in_one_scope(ask.facts, symbol.def, def)) {
            out.add(std::move(other));
        }
    }
}

/// Whether both are members of one type, which may have a part in the file of each: `partial class
/// Till`.
bool of_one_type(const Def& a, const Def& b) {
    if (!a.owner || !b.owner) {
        return false;
    }
    if (key_of(*a.owner) == key_of(*b.owner)) {
        return true;
    }
    const auto part = [](const Def& of) {
        const auto type = of.facts->defs.parent[of.def];
        return type != kNone &&
                       (of.facts->defs.modifiers[type] & analysis::extract::modifier::partial) != 0
                   ? of.facts->str(of.facts->defs.qualified_name[type])
                   : std::string_view{};
    };
    return !part(a).empty() && part(a) == part(b) && a.facts->package == b.facts->package;
}

/// The types that `next`, bases_of or built_on, leads to from `type` by what is proven.
std::set<EndKey> led_to(Service& service, const Symbol& type, const auto& next,
                        const std::stop_token& stop) {
    std::set<EndKey> out;
    std::vector<Symbol> open{type};
    while (!open.empty()) {
        const Symbol from = std::move(open.back());
        open.pop_back();
        for (Symbol& each : next(service, from, stop)) {
            if (each.certain && out.insert(key_of(each)).second) {
                open.push_back(std::move(each));
            }
        }
    }
    return out;
}

/// The types around the one of a member that is renamed, as the texts have them now: one of them
/// may have been typed, or may have another base than was indexed.
class Line {
public:
    Line(Service& service, Def renamed, const std::string& new_name, std::stop_token stop)
        : service_(service), renamed_(std::move(renamed)), name_(new_name), stop_(std::move(stop)) {
    }

    const Def& renamed() const noexcept { return renamed_; }

    /// Whether `other` is a member of one of them, where one of the two hides the other.
    bool has(const Def& other) {
        if (!renamed_.owner || !other.owner || private_to_its_type(renamed_)) {
            return false;
        }
        if (!below_) {
            below_ = led_to(service_, *renamed_.owner, built_on, stop_);
            above_ = led_to(service_, *renamed_.owner, bases_of, stop_);
        }
        const auto type = key_of(*other.owner);
        return below_->contains(type) || (above_.contains(type) && !private_to_its_type(other));
    }

private:
    bool private_to_its_type(const Def& of) const {
        return indexer::own_alone({of.facts, of.def}, name_);
    }

    Service& service_;
    Def renamed_;
    const std::string& name_;
    std::stop_token stop_;
    std::optional<std::set<EndKey>> below_; // both, once the first asks
    std::set<EndKey> above_;
};

/// Those that its type has in another file, or one above or below that, where one of them or what
/// ties the two types is typed and not saved.
void add_typed_elsewhere(Service& service, Places& places, const Symbol& symbol,
                         const std::string& new_name, const std::stop_token& stop, Ends& out) {
    const auto snap = symbol.snap     ? symbol.snap
                      : symbol.folder ? symbol.folder->snapshot(stop)
                                      : nullptr;
    if (!snap || (symbol.row == kNoRow && (!symbol.view || symbol.def == kNone))) {
        return;
    }
    const std::string_view language = symbol.row != kNoRow
                                          ? snap->symbols().language(symbol.row)
                                          : std::string_view(symbol.view->facts(stop).language);
    std::optional<Line> line; // read for the first that has the name: most often nothing has
    const auto look = [&](Symbol other) {
        if (!line) {
            auto own = def_of(service, places, snap, symbol, stop);
            if (!own || !own->owner) {
                return;
            }
            line.emplace(service, std::move(*own), new_name, stop);
        }
        const Def& own = line->renamed();
        const auto its = def_of(service, places, snap, other, stop);
        if (!its || indexer::side_by_side({own.facts, own.def}, {its->facts, its->def}) !=
                        indexer::SideBySide::hidden) {
            return;
        }
        // In its own text add_typed() has looked at its type, and the index at what it has of both.
        const bool elsewhere = !other.view || other.view != symbol.view;
        const bool fresh = symbol.row == kNoRow || other.row == kNoRow;
        if ((elsewhere && fresh && of_one_type(own, *its)) || line->has(*its)) {
            out.add(std::move(other));
        }
    };
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap, language)) {
        if (document.view->language() == nullptr) {
            continue;
        }
        for (const auto def : document.view->declared(stop).called(new_name)) {
            look(
                asked_of(service, symbol.folder, snap, document, stop).symbol(def, true, new_name));
        }
    }
    if (symbol.row == kNoRow) {
        for_same_name_rows(*snap, new_name, language, [&](Row row) {
            look(symbol_for_row(service, symbol.folder, snap, row, true, stop));
            return true;
        });
    }
}

} // namespace

void refuse_taken(Service& service, Places& places, const std::vector<Symbol>& renamed,
                  const indexer::NameFamily& family, const std::string& new_name,
                  const std::stop_token& stop) {
    Ends found;
    if (!renamed.empty()) {
        add_indexed(service, renamed.front(), family, new_name, stop, found);
    }
    for (const Symbol& each : renamed) {
        add_typed(service, each, new_name, stop, found);
        add_typed_elsewhere(service, places, each, new_name, stop, found);
    }
    std::vector<std::string> lines;
    for (const Symbol& each : found.take()) {
        if (const auto at = place(places, each, stop)) {
            lines.push_back(line_in(at->text, at->name.begin));
        }
    }
    if (!lines.empty()) {
        refuse("rename of `" + renamed.front().name + "` refused: `" + new_name +
                   "` is something else there already (" + first_ten(lines) +
                   "), and one of the two would hide the other; nothing was changed",
               "choose another name, or rename those first; or use the MCP rename tool, whose keep "
               "says that this is meant");
    }
}

} // namespace ulsp::lsp::detail
