#include "lsp/unsaved_documents.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/node_parts.hpp"
#include "index/name_syntax.hpp"
#include "lsp/other_names.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

using indexer::NamePlace;

/// How a word that is no reference and no definition stands there; nullopt: it is no name of the
/// code, or a variable of a function alone.
std::optional<Spelled::How> stands_as(const NamePlace& place) {
    switch (place.kind) {
    case NamePlace::Kind::text:
    case NamePlace::Kind::quoted:
    case NamePlace::Kind::other_name:
        return std::nullopt;
    case NamePlace::Kind::local:
        return place.shorthand ? std::optional(Spelled::How::key) : std::nullopt;
    case NamePlace::Kind::member:
    case NamePlace::Kind::path:
        return Spelled::How::member;
    case NamePlace::Kind::key:
    case NamePlace::Kind::label:
        return Spelled::How::key;
    case NamePlace::Kind::plain:
        return Spelled::How::bare;
    }
    return std::nullopt;
}

} // namespace

/// Those of the folder that `wanted(language)` is true of.
static std::vector<Unsaved> unsaved_where(Service& service, const FolderPtr& folder,
                                          const indexer::IndexSnapshot& snap, const auto& wanted) {
    std::vector<Unsaved> out;
    for (const ViewPtr& view : service.documents().all()) {
        const auto& path = view->path();
        const auto* shown = view->language();
        if (!path || (shown != nullptr && !wanted(shown->id()))) {
            continue;
        }
        auto hit = service.folders().locate(*path);
        if (!hit || hit->folder != folder) {
            continue;
        }
        const auto file = snap.file_index(hit->relative);
        const auto* record = file ? snap.files()[*file].get() : nullptr;
        if (record == nullptr ? shown == nullptr
                              : record->is_config() || record->content == view->content()) {
            continue;
        }
        if (shown != nullptr || wanted(record->extracted->summary().language)) {
            out.push_back({view, std::move(hit->relative), file});
        }
    }
    return out;
}

std::vector<Unsaved> unsaved_documents(Service& service, const FolderPtr& folder,
                                       const indexer::IndexSnapshot& snap) {
    return unsaved_where(service, folder, snap, [](std::string_view) { return true; });
}

std::vector<Unsaved> unsaved_documents(Service& service, const FolderPtr& folder,
                                       const indexer::IndexSnapshot& snap,
                                       std::string_view language) {
    const auto& languages = snap.languages();
    return unsaved_where(service, folder, snap,
                         [&, family = languages.family(language)](std::string_view of) {
                             return languages.family(of) == family;
                         });
}

bool shown_otherwise(const std::vector<Unsaved>& documents, std::uint32_t file) {
    return std::ranges::find(documents, std::optional(file), &Unsaved::file) != documents.end();
}

std::set<std::string, std::less<>> new_types(const Asked& ask) {
    std::set<std::string, std::less<>> out;
    if (!ask.ctx.snap) {
        return out;
    }
    for (const auto& document :
         unsaved_documents(ask.service, ask.ctx.folder, *ask.ctx.snap, ask.facts.language)) {
        const Asked there = asked_of(ask.service, ask.ctx.folder, ask.ctx.snap, document, ask.stop);
        const auto& defs = there.facts.defs;
        for (std::uint32_t d = 0; d < defs.size(); ++d) {
            if (analysis::extract::owns_members(defs.kind[d]) && there.row(d) == kNoRow) {
                out.emplace(there.facts.str(defs.name[d]));
            }
        }
    }
    return out;
}

Asked asked_of(Service& service, const FolderPtr& folder, const indexer::SnapshotPtr& snap,
               const Unsaved& document, const std::stop_token& stop) {
    return {service, document.view, Context{folder, document.relative, snap, document.file}, stop};
}

bool in_a_string(const analysis::parse::TreeHandle& tree, std::uint32_t at) {
    if (!tree) {
        return false;
    }
    const TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree.get()), at, at + 1);
    return !ts_node_is_null(node) && analysis::extract::is_string(analysis::parse::type_of(node));
}

std::vector<Spelled> spelled_in(Asked& ask, std::string_view name) {
    const DocView& view = *ask.view;
    const FileFacts& facts = ask.facts;
    const std::string_view text = view.text();
    std::vector<Spelled> out;
    if (name.empty() || view.language() == nullptr || !may_use(text, name, facts.language)) {
        return out;
    }
    std::map<std::uint32_t, std::uint32_t> refs; // by where the name begins
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (writes(facts, r, name) && facts.refs.keyword_owner(r) == nullptr) {
            refs.try_emplace(ask.cursor(r).begin, r);
        }
    }
    std::map<std::uint32_t, std::uint32_t> defs;
    for (const auto d : view.declared(ask.stop).called(name)) {
        defs.try_emplace(identifier_in(text, facts.defs.name_range[d].bytes, name).begin, d);
    }
    const auto tree = view.tree();
    indexer::NameSyntax syntax(ask.ctx.snap->read_places(), ask.ctx.relative, *view.language(),
                               view.registry(), text, view.content(), facts, ask.stop);
    const auto handed_out = [&](std::uint32_t begin, std::uint32_t end) {
        const auto given =
            syntax.may_hand_out(begin, end) ? syntax.hand_out(begin, end) : std::nullopt;
        return given && given->given && given->module;
    };
    const auto add = [&](Cursor cursor, Spelled::How how) -> Spelled& {
        Spelled& each = out.emplace_back();
        each.cursor = std::move(cursor);
        each.how = how;
        return each;
    };
    const auto visit = [&](std::uint32_t begin, std::uint32_t end) {
        if (const auto def = defs.find(begin); def != defs.end()) {
            add({Cursor::Kind::definition, def->second, std::string(name), begin, end, def->second},
                Spelled::How::bare);
            return;
        }
        const auto place = syntax.at(begin, end);
        Spelled* added = nullptr;
        if (const auto ref = refs.find(begin); ref != refs.end()) {
            const auto how = in_a_string(tree, begin)                      ? Spelled::How::quoted
                             : facts.refs.receiver[ref->second].length > 0 ? Spelled::How::member
                                                                           : Spelled::How::bare;
            added = &add(ask.cursor(ref->second, std::string(name)), how);
        } else if (const auto stands = stands_as(place)) {
            added = &add({Cursor::Kind::word, kNone, std::string(name), begin, end,
                          enclosing_def(facts, begin)},
                         *stands);
        }
        if (added != nullptr) {
            const auto ref =
                added->cursor.kind == Cursor::Kind::reference ? added->cursor.index : kNone;
            added->behind = {place.receiver.empty() && ref != kNone
                                 ? facts.str(facts.refs.receiver[ref])
                                 : place.receiver,
                             place.kind == NamePlace::Kind::path ||
                                 (ref != kNone && facts.refs.receiver_is_path[ref] != 0)};
            added->shorthand = place.shorthand;
            added->handed_out = handed_out(begin, end);
        }
    };
    const auto each = [&](std::string_view word, const auto& wanted) {
        for (auto at = text.find(word); at != std::string_view::npos;
             at = text.find(word, at + 1)) {
            const auto begin = static_cast<std::uint32_t>(at);
            const auto end = begin + static_cast<std::uint32_t>(word.size());
            if (indexer::whole_word(text, begin, end) && wanted(begin)) {
                visit(begin, end);
            }
        }
    };
    each(name, [](std::uint32_t) { return true; });
    if (const auto other = spelling(name, facts.language); other != name) {
        std::set<std::uint32_t> known;
        for (const Spelled& place : out) {
            known.insert(place.cursor.begin);
        }
        // `level` by itself is another name than `level=`.
        each(other, [&](std::uint32_t at) { return refs.contains(at) && !known.contains(at); });
        std::ranges::stable_sort(out, {}, [](const Spelled& place) { return place.cursor.begin; });
    }
    return out;
}

} // namespace ulsp::lsp::detail
