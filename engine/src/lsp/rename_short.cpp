#include "lsp/rename_short.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/callers.hpp"
#include "index/short_names.hpp"
#include "index/single_refs.hpp"
#include "lsp/ends.hpp"
#include "lsp/owners.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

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
    const std::string becomes(symbol.row != kNoRow
                                  ? indexer::shortened(*snap, symbol.row, new_name)
                                  : indexer::shortened(symbol.view->language()->rules(), new_name));
    if (symbol.row == kNoRow) {
        refuse_ahead(*snap, symbol, brief, language);
    }
    for (const auto& site : family.nodes.empty() ? std::vector<indexer::ReferenceSite>{}
                                                 : indexer::family_short_sites(*snap, family)) {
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
    for (const auto& document : unsaved_documents(service, symbol.folder, *snap, language)) {
        const FileFacts& facts = document.view->facts(stop);
        for (const auto ref : written_as(facts, brief)) {
            const auto range = facts.refs.range[ref];
            Context ctx{symbol.folder, document.relative, snap, document.file};
            Owners owners(service, document.view, std::move(ctx), stop);
            const std::string on(facts.str(facts.refs.receiver[ref]));
            // The edges of a file that has another text are of what it said of the name then.
            const auto its = document.file
                                 ? std::nullopt
                                 : owners.named(on.empty() ? symbol.name : on + "." + symbol.name,
                                                owners.here());
            if (!its || !same_definition(owners.symbol(*its), symbol)) {
                refuse_brief(symbol, brief, document.relative, range.start_line);
            }
            edits.push_back({places.doc(document.view),
                             indexer::identifier_in(document.view->text(), range.bytes, brief),
                             becomes});
        }
    }
}

} // namespace ulsp::lsp::detail
