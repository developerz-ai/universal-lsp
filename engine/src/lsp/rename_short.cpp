#include "lsp/rename_short.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/callers.hpp"
#include "index/short_names.hpp"
#include "index/single_refs.hpp"
#include "lsp/ends.hpp"
#include "lsp/owners.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

/// `Audit` of `AuditAttribute`; "" where an attribute writes its whole name.
std::string brief_name(const Symbol& symbol, const std::stop_token& stop) {
    if (symbol.snap && symbol.row != kNoRow) {
        return std::string(indexer::short_name(*symbol.snap, symbol.row));
    }
    if (!symbol.view || symbol.def == kNone ||
        !analysis::extract::names_type(symbol.view->facts(stop).defs.kind[symbol.def])) {
        return {};
    }
    const auto brief = indexer::shortened(symbol.view->language()->rules(), symbol.name);
    return brief == symbol.name ? std::string() : std::string(brief);
}

/// The references of `facts`, of the language of the type, that write `brief` as an attribute.
std::vector<std::uint32_t> written_as(const FileFacts& facts, std::string_view brief) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.context[r] == analysis::extract::RefContext::decorate &&
            facts.written(r) == brief) {
            out.push_back(r);
        }
    }
    return out;
}

[[noreturn]] void refuse_brief(const Symbol& symbol, std::string_view brief, std::string_view path,
                               std::uint32_t line) {
    refuse("rename of `" + symbol.name + "` refused: `" + std::string(brief) + "` in " +
               std::string(path) + ":" + std::to_string(line + 1) +
               " is not proven to mean it; nothing was changed",
           "save that file and retry, or use the MCP rename tool, whose allow_heuristic and keep "
           "say what to do with it");
}

/// Of the type that only a document has: a file may write it that was indexed before.
void refuse_ahead(const indexer::IndexSnapshot& snap, const Symbol& symbol, std::string_view brief,
                  std::string_view language) {
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        const auto& record = *snap.files()[f];
        if (record.is_config() || record.extracted->summary().language != language ||
            !analysis::extract::may_have(record.extracted->beside().words, brief)) {
            continue;
        }
        const FileFacts& facts = record.extracted->facts();
        indexer::ProvenOf proven(snap, f, symbol.name);
        for (const auto ref : written_as(facts, brief)) {
            if (proven.of(ref, facts.refs.enclosing[ref]).empty()) {
                refuse_brief(symbol, brief, record.path, facts.refs.range[ref].start_line);
            }
        }
    }
}

/// Whether the index has a type of `language` that is called `name`.
bool has_type(const indexer::IndexSnapshot& snap, std::string_view name,
              std::string_view language) {
    const auto& t = snap.symbols();
    return std::ranges::any_of(snap.exact(name), [&](Row row) {
        return t.live(row) && t.name(row) == name && t.language(row) == language &&
               analysis::graph::names_type(t.kind[row]);
    });
}

/// What an attribute has to write once `symbol` is called `new_name`: indexer::shortened(), which
/// asks the index for a type of the short name, and the whole name too where one of `documents` has
/// one. For a `symbol` that the index has not nobody has asked it.
std::string written_in_an_attribute(const indexer::IndexSnapshot& snap, const Symbol& symbol,
                                    std::string_view language, const std::string& new_name,
                                    const std::vector<Unsaved>& documents,
                                    const std::stop_token& stop) {
    const auto* its = snap.languages().find(language);
    const std::string brief(symbol.row != kNoRow ? indexer::shortened(snap, symbol.row, new_name)
                            : its != nullptr     ? indexer::shortened(its->rules(), new_name)
                                                 : new_name);
    const bool ahead = symbol.row == kNoRow && has_type(snap, brief, language);
    const bool taken = ahead || std::ranges::any_of(documents, [&](const Unsaved& document) {
                           const auto& defs = document.view->facts(stop).defs;
                           return std::ranges::any_of(
                               document.view->declared(stop).called(brief), [&](std::uint32_t def) {
                                   return analysis::extract::names_type(defs.kind[def]);
                               });
                       });
    return taken ? new_name : brief;
}

/// Whether reference `ref` of `document`, whose file has another text in the index, stands as those
/// did there which that proves to mean the type: `sites`, all that it knows, by file and offset.
bool stands_as_proven(const indexer::IndexSnapshot& snap, const Unsaved& document,
                      std::uint32_t ref, const std::vector<indexer::ReferenceSite>& sites,
                      const std::stop_token& stop) {
    const auto file = document.file;
    if (!file) {
        return false; // of no index: nothing is proven of it
    }
    const auto compared = document.view->compared(snap.files()[*file], stop);
    const auto* were = compared->as(ref);
    const auto place = [](const indexer::ReferenceSite& s) { return std::pair(s.file, s.begin); };
    return were != nullptr && std::ranges::all_of(*were, [&](std::uint32_t begin) {
               const std::pair at(*file, begin);
               const auto site = std::ranges::lower_bound(sites, at, {}, place);
               return site != sites.end() && place(*site) == at && site->certain;
           });
}

/// The same of a document that the index has no file of, by what its own text says.
bool means(Service& service, const indexer::SnapshotPtr& snap, const Unsaved& document,
           std::uint32_t ref, const Symbol& symbol, const std::stop_token& stop) {
    const FileFacts& facts = document.view->facts(stop);
    Owners owners(service, document.view,
                  Context{symbol.folder, document.relative, snap, std::nullopt}, stop);
    const std::string on(facts.str(facts.refs.receiver[ref]));
    const auto its = owners.named(on.empty() ? symbol.name : on + "." + symbol.name, owners.here());
    return its && same_definition(owners.symbol(*its), symbol);
}

} // namespace

void add_short(Service& service, Places& places, const Symbol& symbol,
               const indexer::NameFamily& family, const std::string& new_name,
               std::vector<Edit>& edits, const std::stop_token& stop) {
    const auto brief = brief_name(symbol, stop);
    const auto snap = symbol.snap     ? symbol.snap
                      : symbol.folder ? symbol.folder->snapshot(stop)
                                      : nullptr;
    if (brief.empty() || !snap) {
        return;
    }
    const std::string language(symbol.row != kNoRow
                                   ? snap->symbols().language(symbol.row)
                                   : std::string_view(symbol.view->facts(stop).language));
    const auto documents = unsaved_documents(service, symbol.folder, *snap, language);
    const std::string becomes =
        written_in_an_attribute(*snap, symbol, language, new_name, documents, stop);
    if (symbol.row == kNoRow) {
        refuse_ahead(*snap, symbol, brief, language);
    }
    const auto sites = family.nodes.empty() ? std::vector<indexer::ReferenceSite>{}
                                            : indexer::family_short_sites(*snap, family);
    for (const auto& site : sites) {
        if (shown_otherwise(documents, site.file)) {
            continue; // its text is asked below
        }
        const auto& path = snap->files()[site.file]->path;
        const auto text = places.file(*symbol.folder, path);
        const auto size = site.end - site.begin;
        if (!site.certain || !text ||
            text->locator->text().substr(
                std::min<std::size_t>(site.begin, text->locator->text().size()), size) != site.as) {
            refuse_brief(symbol, site.as, path, site.line);
        }
        edits.push_back({*text, {site.begin, site.end}, becomes});
    }
    for (const auto& document : documents) {
        const FileFacts& facts = document.view->facts(stop);
        for (const auto ref : written_as(facts, brief)) {
            const auto range = facts.refs.range[ref];
            if (!(document.file ? stands_as_proven(*snap, document, ref, sites, stop)
                                : means(service, snap, document, ref, symbol, stop))) {
                refuse_brief(symbol, brief, document.relative, range.start_line);
            }
            edits.push_back({places.doc(document.view),
                             indexer::identifier_in(document.view->text(), range.bytes, brief),
                             becomes});
        }
    }
}

} // namespace ulsp::lsp::detail
