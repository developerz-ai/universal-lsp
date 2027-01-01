#include "lsp/rename_short.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "engine/index/callers.hpp"
#include "index/short_names.hpp"
#include "index/single_refs.hpp"
#include "lsp/compared.hpp"
#include "lsp/ends.hpp"
#include "lsp/owners.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/unsaved_documents.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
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

/// Of the type that only a document has: a file may write it that was indexed before. Not one of
/// `documents`, whose text is asked for itself.
void refuse_ahead(const indexer::IndexSnapshot& snap, const Symbol& symbol, std::string_view brief,
                  std::string_view language, const std::vector<Unsaved>& documents) {
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        const auto& record = *snap.files()[f];
        if (record.is_config() || shown_otherwise(documents, f) ||
            record.extracted->summary().language != language ||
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

/// What an attribute has to write once the type is called `new_name`: that without its suffix, and
/// the whole name where a type of `snap` or of one of `documents` has the short one. `[Trace]` is
/// no compiler's to say then, and neither is `[TraceAttribute]` beside a `TraceAttributeAttribute`:
/// behind an `@` stands the name and no other. `old_name` is the type's until then.
std::string written_in_an_attribute(const indexer::IndexSnapshot& snap, std::string_view language,
                                    std::string_view old_name, const std::string& new_name,
                                    const std::vector<Unsaved>& documents,
                                    const std::stop_token& stop) {
    const auto* its = snap.languages().find(language);
    if (its == nullptr || its->rules().attribute_suffix.empty()) {
        return new_name;
    }
    std::string brief(indexer::shortened(its->rules(), new_name));
    const auto taken = [&](const std::string& name) {
        return has_type(snap, name, language) ||
               std::ranges::any_of(documents, [&](const Unsaved& document) {
                   const auto& defs = document.view->facts(stop).defs;
                   return std::ranges::any_of(
                       document.view->declared(stop).called(name), [&](std::uint32_t def) {
                           return analysis::extract::names_type(defs.kind[def]);
                       });
               });
    };
    if (brief != new_name && !taken(brief)) {
        return brief;
    }
    const std::string whole = new_name + std::string(its->rules().attribute_suffix);
    return (whole != old_name && taken(whole) ? "@" : "") + new_name;
}

/// Whether reference `ref` of `document`, whose file has another text in the index, stands as those
/// did there which that proves to mean `symbol`: `sites`, all that it knows, by file and offset.
/// Not where it proves them to mean another type of the name; nullopt: it does not say.
std::optional<bool> stands_for_it(const indexer::IndexSnapshot& snap, const Unsaved& document,
                                  std::uint32_t ref, const Symbol& symbol,
                                  const std::vector<indexer::ReferenceSite>& sites,
                                  const std::stop_token& stop) {
    if (!document.file) {
        return std::nullopt;
    }
    const std::uint32_t file = *document.file;
    const auto& record = snap.files()[file];
    const auto compared = document.view->compared(record, stop);
    const auto* were = compared->as(ref);
    if (were == nullptr) {
        return std::nullopt;
    }
    const auto place = [](const indexer::ReferenceSite& s) { return std::pair(s.file, s.begin); };
    const auto listed = [&](std::uint32_t begin) {
        const std::pair at(file, begin);
        const auto site = std::ranges::lower_bound(sites, at, {}, place);
        return site != sites.end() && place(*site) == at ? &*site : nullptr;
    };
    if (std::ranges::all_of(*were, [&](std::uint32_t begin) {
            const auto* site = listed(begin);
            return site != nullptr && site->certain;
        })) {
        return true;
    }
    const FileFacts& facts = record->extracted->facts();
    indexer::ProvenOf proven(snap, file, symbol.name);
    const auto of_another = [&](std::uint32_t begin) {
        const auto& ranges = facts.refs.range;
        const auto its = std::ranges::find_if(
            ranges, [&](const auto& range) { return range.bytes.begin == begin; });
        const auto row = static_cast<std::uint32_t>(its - ranges.begin());
        return its != ranges.end() && listed(begin) == nullptr &&
               !proven.of(row, facts.refs.enclosing[row]).empty();
    };
    return std::ranges::all_of(*were, of_another) ? std::optional(false) : std::nullopt;
}

/// The same of a document that the index has no file of, by what its own text says.
std::optional<bool> means(Service& service, const indexer::SnapshotPtr& snap,
                          const Unsaved& document, std::uint32_t ref, const Symbol& symbol,
                          const std::stop_token& stop) {
    const FileFacts& facts = document.view->facts(stop);
    Owners owners(service, document.view,
                  Context{symbol.folder, document.relative, snap, std::nullopt}, stop);
    const std::string on(facts.str(facts.refs.receiver[ref]));
    const auto its = owners.named(on.empty() ? symbol.name : on + "." + symbol.name, owners.here());
    return its ? std::optional(same_definition(owners.symbol(*its), symbol)) : std::nullopt;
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
        written_in_an_attribute(*snap, language, symbol.name, new_name, documents, stop);
    if (symbol.row == kNoRow) {
        refuse_ahead(*snap, symbol, brief, language, documents);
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
            const auto its = document.file
                                 ? stands_for_it(*snap, document, ref, symbol, sites, stop)
                                 : means(service, snap, document, ref, symbol, stop);
            if (!its) {
                refuse_brief(symbol, brief, document.relative, range.start_line);
            }
            if (!*its) {
                continue; // of another type of the name
            }
            edits.push_back({places.doc(document.view),
                             indexer::identifier_in(document.view->text(), range.bytes, brief),
                             becomes});
        }
    }
}

} // namespace ulsp::lsp::detail
