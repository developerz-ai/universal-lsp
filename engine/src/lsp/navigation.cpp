#include "lsp/navigation.hpp"

#include "analysis/extract/arity.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/symbol_parts.hpp"
#include "lsp/renamed_defs.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <optional>
#include <string_view>

namespace ulsp::lsp::detail {
namespace {

using analysis::extract::Span;

bool word_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_' || c == '$' || u >= 0x80U;
}

bool contains(Span span, std::uint32_t offset) noexcept {
    return span.begin <= offset && offset <= span.end && !span.empty();
}

struct Identity {
    std::string_view qualified_name;
    analysis::extract::DefKind kind;
    std::uint32_t ordinal;

    friend bool operator==(const Identity&, const Identity&) = default;
};

Identity identity(const FileFacts& facts, std::uint32_t def) {
    return {facts.str(facts.defs.qualified_name[def]), facts.defs.kind[def],
            facts.defs.ordinal[def]};
}

const FileFacts* snapshot_facts(const indexer::IndexSnapshot& snap, std::uint32_t file) {
    const auto& record = snap.files()[file];
    return record->is_config() ? nullptr : &record->extracted->facts();
}

} // namespace

std::uint32_t enclosing_def(const FileFacts& facts, std::uint32_t offset) noexcept {
    std::uint32_t innermost = kNone;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (contains(facts.defs.range[d].bytes, offset)) {
            innermost = d; // document order: the last container is the innermost
        }
    }
    return innermost;
}

std::optional<Cursor> cursor_at(const DocView& view, const FileFacts& facts, std::uint32_t offset) {
    Cursor cursor;
    cursor.enclosing = enclosing_def(facts, offset);
    std::uint32_t best = UINT32_MAX;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        const Span name = facts.defs.name_range[d].bytes;
        if (contains(name, offset) && name.end - name.begin < best) {
            best = name.end - name.begin;
            cursor = {Cursor::Kind::definition,
                      d,
                      std::string(facts.str(facts.defs.name[d])),
                      name.begin,
                      name.end,
                      cursor.enclosing};
        }
    }
    // `operator Row()`: its name has a type in it, in C# is one, and that is what is pointed at.
    const bool around_a_type =
        cursor.kind == Cursor::Kind::definition &&
        (facts.defs.modifiers[cursor.index] & analysis::extract::modifier::implicit) != 0;
    if (cursor.kind == Cursor::Kind::definition && !around_a_type) {
        return cursor;
    }
    best += around_a_type ? 1 : 0;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const std::string_view name = facts.written(r);
        const Span ident = identifier_in(view.text(), facts.refs.range[r].bytes, name);
        // `class Low(n: Int) : Box(n)`: the call stands at its `(`, and behind it is `n`.
        const bool touches = offset < ident.end ||
                             (ident.end > ident.begin && word_byte(view.text()[ident.end - 1]));
        if (touches && contains(ident, offset) && ident.end - ident.begin < best) {
            best = ident.end - ident.begin;
            cursor = {Cursor::Kind::reference, r, std::string(name), ident.begin, ident.end,
                      facts.refs.enclosing[r]};
        }
    }
    if (cursor.kind == Cursor::Kind::reference || around_a_type) {
        return cursor;
    }
    cursor.kind = Cursor::Kind::word;
    // Not a word by its spelling alone: the `second` of Kotlin's "$second", `<my-part>`.
    const auto* names = view.names({});
    if (const auto* member = names == nullptr ? nullptr : names->member_at(offset)) {
        cursor.name = std::string(member->name);
        cursor.begin = member->position;
        cursor.end = member->end();
        return cursor;
    }
    if (const auto* use = names == nullptr ? nullptr : names->at(offset)) {
        cursor.name = std::string(use->name);
        cursor.begin = use->position;
        cursor.end = use->end();
        return cursor;
    }
    const std::string_view text = view.text();
    std::uint32_t begin = std::min<std::uint32_t>(offset, static_cast<std::uint32_t>(text.size()));
    std::uint32_t end = begin;
    while (begin > 0 && word_byte(text[begin - 1])) {
        --begin;
    }
    while (end < text.size() && word_byte(text[end])) {
        ++end;
    }
    if (begin == end || std::isdigit(static_cast<unsigned char>(text[begin])) != 0) {
        return std::nullopt;
    }
    cursor.name = std::string(text.substr(begin, end - begin));
    cursor.begin = begin;
    cursor.end = end;
    return cursor;
}

Context context_of(Service& service, const DocView& view, const std::stop_token& stop) {
    Context context;
    const std::optional<std::filesystem::path>& path = view.path();
    if (!path) {
        return context;
    }
    const auto hit = service.folders().locate(path.value());
    if (!hit) {
        return context;
    }
    context.folder = hit->folder;
    context.relative = hit->relative;
    context.snap = hit->folder->snapshot(stop);
    if (context.snap) {
        context.file = context.snap->file_index(context.relative);
    }
    return context;
}

ViewPtr open_view(Service& service, const Folder& folder, std::string_view relative) {
    return service.documents().find_path(folder.root / core::path_from_utf8(relative));
}

/// def_like() by the identity alone.
static std::uint32_t def_at_place(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const Identity want = identity(from, def);
    const auto count = static_cast<std::uint32_t>(in.defs.size());
    // From where it was: an edit moves it by the few that it adds or takes away above it, and who
    // asks of a thousand definitions goes through no thousand for each.
    for (std::uint32_t away = 0; away <= std::max(def, count); ++away) {
        if (away <= def && def - away < count && identity(in, def - away) == want) {
            return def - away;
        }
        if (def + away < count && identity(in, def + away) == want) {
            return def + away;
        }
    }
    return kNone;
}

namespace {

/// What tells a definition from another of its name: how it is called as its facts say it, else how
/// many arguments it takes, and in C and C++ of which types. Nothing where none of them does.
struct Taken {
    std::string_view called_with;
    std::uint8_t least = 0;
    std::uint8_t most = 0;
    analysis::extract::CppTypes types = 0;

    friend bool operator==(const Taken&, const Taken&) = default;
};

std::optional<Taken> taken(const FileFacts& facts, std::uint32_t def) {
    if (const auto said = facts.called_with(def); !said.empty()) {
        return Taken{.called_with = said};
    }
    const auto& arity = *facts.arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def) {
        return std::nullopt;
    }
    const auto row = static_cast<std::size_t>(at - arity.function.begin());
    return Taken{.called_with = {},
                 .least = arity.least[row],
                 .most = arity.most[row],
                 .types = arity.types(row)};
}

} // namespace

bool told_by_what_it_takes(const FileFacts& facts, std::uint32_t def) {
    return taken(facts, def).has_value();
}

/// The definition of `in` that has the full name, the kind and the parameters of `def`, which is
/// told from others of its name by those; kNone for none, `but` among them.
static std::uint32_t called_as(const FileFacts& from, std::uint32_t def, const FileFacts& in,
                               std::uint32_t but = kNone) {
    const Identity want = identity(from, def);
    const auto takes = taken(from, def);
    for (std::uint32_t d = 0; d < in.defs.size(); ++d) {
        const Identity each = identity(in, d);
        if (d != but && each.qualified_name == want.qualified_name && each.kind == want.kind &&
            taken(in, d) == takes) {
            return d;
        }
    }
    return kNone;
}

/// Whether both have as many definitions of the full name and the kind of `def`, one of `from`.
static bool as_many(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const Identity want = identity(from, def);
    const auto count = [&](const FileFacts& facts) {
        std::size_t out = 0;
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            const Identity each = identity(facts, d);
            out += each.qualified_name == want.qualified_name && each.kind == want.kind ? 1U : 0U;
        }
        return out;
    };
    return count(from) == count(in);
}

std::uint32_t def_like(const FileFacts& from, std::uint32_t def, const FileFacts& in) {
    const auto placed = def_at_place(from, def, in);
    const auto takes = taken(from, def);
    if (!takes || (placed != kNone && taken(in, placed) == takes)) {
        return placed;
    }
    // An overload that was typed above another has the place that this one had.
    if (const auto same = called_as(from, def, in); same != kNone) {
        return same;
    }
    // It has other parameters by now, but where the one at its place is another's. With an overload
    // more or less than there were nobody tells which of them that is.
    const bool another =
        placed != kNone && (called_as(in, placed, from, def) != kNone ||
                            (indexer::overloads(in.language) && !as_many(from, def, in)));
    return another ? kNone : placed;
}

std::uint32_t live_def(const indexer::IndexSnapshot& snap, Row row, const DocView& view,
                       const std::stop_token& stop) {
    const auto file = snap.row_file(row);
    const FileFacts* indexed = snapshot_facts(snap, file);
    if (indexed == nullptr) {
        return kNone;
    }
    const auto was = snap.row_def(row);
    const auto same = def_like(*indexed, was, view.facts(stop));
    if (same != kNone || view.content() == snap.files()[file]->content) {
        return same;
    }
    const auto renamed = view.renamed(snap.files()[file], stop);
    const auto its = renamed->now.find(was);
    return its == renamed->now.end() ? kNone : its->second;
}

Row indexed_row(const indexer::IndexSnapshot& snap, std::uint32_t file, const FileFacts& live,
                std::uint32_t def) {
    const FileFacts* indexed = snapshot_facts(snap, file);
    if (indexed == nullptr) {
        return kNoRow;
    }
    const auto was = def_like(live, def, *indexed);
    return was == kNone ? kNoRow : snap.rows_of_file(file)[was];
}

Row indexed_row(const indexer::IndexSnapshot& snap, std::uint32_t file, const DocView& view,
                std::uint32_t def, const std::stop_token& stop) {
    const Row same = indexed_row(snap, file, view.facts(stop), def);
    if (same != kNoRow || snap.files()[file]->is_config() ||
        view.content() == snap.files()[file]->content) {
        return same;
    }
    const auto renamed = view.renamed(snap.files()[file], stop);
    const auto its = renamed->was.find(def);
    return its == renamed->was.end() ? kNoRow : snap.rows_of_file(file)[its->second];
}

void for_same_name_rows(const indexer::IndexSnapshot& snap, std::string_view name,
                        std::string_view language, const std::function<bool(Row)>& visit) {
    const auto& languages = snap.languages();
    const std::string_view want = languages.family(language);
    for (const Row row : snap.exact(name)) {
        if (!snap.symbols().live(row) || snap.symbols().name(row) != name) {
            continue;
        }
        const auto& file = snap.files()[snap.row_file(row)];
        if (file->is_config() || languages.family(file->extracted->summary().language) != want ||
            (want != "markdown" &&
             snap.symbols().kind[row] == analysis::graph::NodeKind::section)) {
            continue;
        }
        if (!visit(row)) {
            return;
        }
    }
}

Symbol symbol_for_row(Service& service, const FolderPtr& folder, const indexer::SnapshotPtr& snap,
                      Row row, bool certain, const std::stop_token& stop) {
    Symbol symbol{
        folder, snap, row, nullptr, kNone, certain, std::string(snap->symbols().name(row))};
    const std::string& path = snap->files()[snap->row_file(row)]->path;
    if (ViewPtr view = open_view(service, *folder, path); view && view->language() != nullptr) {
        symbol.def = live_def(*snap, row, *view, stop);
        symbol.view = std::move(view);
    }
    return symbol;
}

std::vector<Symbol> twins(Service& service, const Symbol& symbol, const std::stop_token& stop) {
    std::vector<Symbol> out;
    if (!symbol.snap || symbol.row == kNoRow) {
        return out;
    }
    const auto& graph = symbol.snap->graph();
    const auto self = symbol.snap->row_node(symbol.row);
    for (const auto node : graph.entity(self)) {
        if (node != self) {
            out.push_back(symbol_for_row(service, symbol.folder, symbol.snap, graph.ref(node).row,
                                         symbol.certain, stop));
        }
    }
    return out;
}

Places::Text Places::doc(const ViewPtr& view) {
    views_.push_back(view);
    return {view->uri(), &view->locator(), view->client_version()};
}

std::optional<Places::Text> Places::file(const Folder& folder, std::string_view relative) {
    if (ViewPtr open = open_view(service_, folder, relative)) {
        return doc(open);
    }
    const std::string key = core::path_to_utf8(folder.root / core::path_from_utf8(relative));
    auto found = disk_.find(key);
    if (found == disk_.end()) {
        const auto path = core::path_from_utf8(relative);
        if (workspace::over_index_limit(folder.root / path)) {
            return std::nullopt; // grown since it was indexed, which has it no more either
        }
        auto mapped = core::MappedFile::open_beneath(folder.root, path);
        if (!mapped) {
            return std::nullopt; // deleted since it was indexed
        }
        found =
            disk_.emplace(key, std::make_unique<Owned>(std::string(mapped.value().view()))).first;
    }
    return Text{service_.uri_for(folder, relative), &found->second->locator};
}

std::optional<DefPlace> place(Places& places, const Symbol& symbol, const std::stop_token& stop) {
    DefPlace out;
    if (symbol.local && symbol.def == kNone) {
        out.text = places.doc(symbol.view);
        out.name = out.whole = symbol.local->declaration();
        return out;
    }
    if (symbol.param != kNone && !symbol.local) {
        // A parameter has no definition row: facts and def stay unset.
        const FileFacts* facts = nullptr;
        if (symbol.view) {
            facts = &symbol.view->facts(stop);
            out.text = places.doc(symbol.view);
        } else if (symbol.snap && symbol.param_file != kNone) {
            const auto& indexed = symbol.snap->files()[symbol.param_file];
            auto text = places.file(*symbol.folder, indexed->path);
            if (!text || (symbol.requires_exact_text &&
                          core::hash128(text->locator->text()) != indexed->content)) {
                return std::nullopt;
            }
            facts = snapshot_facts(*symbol.snap, symbol.param_file);
            out.text = *text;
        }
        if (facts == nullptr || symbol.param >= facts->params.size()) {
            return std::nullopt;
        }
        out.name = out.whole = facts->params.span[symbol.param];
        return out;
    }
    if (symbol.module != kNone) {
        auto text = places.file(*symbol.folder, symbol.snap->files()[symbol.module]->path);
        if (!text) {
            return std::nullopt;
        }
        out.text = *text;
        return out; // where it starts
    }
    if (symbol.view) {
        if (symbol.syntax_span) {
            out.text = places.doc(symbol.view);
            out.name = out.whole = *symbol.syntax_span;
            return out;
        }
        if (symbol.def == kNone) {
            return std::nullopt; // indexed, but gone from the open buffer
        }
        out.facts = &symbol.view->facts(stop);
        out.def = symbol.def;
        out.text = places.doc(symbol.view);
    } else if (symbol.snap && symbol.row != kNoRow) {
        const std::uint32_t file = symbol.snap->row_file(symbol.row);
        const auto& indexed = symbol.snap->files()[file];
        auto text = places.file(*symbol.folder, indexed->path);
        if (!text || (symbol.requires_exact_text &&
                      core::hash128(text->locator->text()) != indexed->content)) {
            return std::nullopt;
        }
        out.facts = snapshot_facts(*symbol.snap, file);
        if (out.facts == nullptr) {
            return std::nullopt;
        }
        out.def = symbol.snap->row_def(symbol.row);
        out.text = *text;
    } else {
        return std::nullopt;
    }
    out.name = out.facts->defs.name_range[out.def].bytes;
    out.whole = out.facts->defs.range[out.def].bytes;
    return out;
}

rpc::MutVal location_of(rpc::MutDoc& out, const DefPlace& place, text::PositionEncoding encoding) {
    return location_json(out, place.text.uri, *place.text.locator, place.name.begin, place.name.end,
                         encoding);
}

} // namespace ulsp::lsp::detail
