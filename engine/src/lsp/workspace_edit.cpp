#include "lsp/workspace_edit.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/index/disk_looks.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace ulsp::lsp::detail {

namespace {

rpc::RpcError modified(const std::string& uri) {
    return {rpc::ErrorCode::content_modified, "lsp workspace edit",
            uri + " was edited while the answer was worked out; nothing was changed", "ask again"};
}

} // namespace

void OpenTexts::check(const std::vector<Edit>& edits) const {
    const auto now = documents_.all(); // by URI, as those are
    const auto [one,
                other] = std::ranges::mismatch(begun_, now, [](const ViewPtr& a, const ViewPtr& b) {
        // A save parses the same text again.
        return a->uri() == b->uri() && a->version() == b->version() && a->content() == b->content();
    });
    if (one != begun_.end() || other != now.end()) {
        throw modified(one != begun_.end() ? (*one)->uri() : (*other)->uri());
    }
    std::set<const Locator*> known; // a document has one for all of its edits
    for (const Edit& edit : edits) {
        if (!edit.text.version || !known.insert(edit.text.locator).second) {
            continue;
        }
        const auto its = std::ranges::find(begun_, edit.text.uri, &DocView::uri);
        if (its == begun_.end() || (*its)->text() != edit.text.locator->text()) {
            throw modified(edit.text.uri);
        }
    }
}

void refuse_written_since(Service& service, const Folder& folder,
                          const indexer::IndexSnapshot& snap, std::string_view name,
                          const std::vector<Edit>& edits) {
    name = name.substr(name.rfind('.') + 1); // `Till` of `Shop.Desk.Till`; npos + 1 is 0
    std::set<std::string_view> edited;
    for (const Edit& edit : edits) {
        if (!edit.text.version) {
            edited.insert(edit.text.uri);
        }
    }
    indexer::DiskLooks looks; // a file is read where a stat does not tell
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        const auto& record = *snap.files()[f];
        if (record.is_config() ||
            !(analysis::extract::may_have(record.extracted->beside().words, name) ||
              edited.contains(service.uri_for(folder, record.path))) ||
            open_view(service, folder, record.path) || looks.as_indexed(snap, folder.root, f)) {
            continue;
        }
        const auto file =
            core::MappedFile::open_beneath(folder.root, core::path_from_utf8(record.path));
        if (!file || core::hash128(file.value().view()) != record.content) {
            throw rpc::RpcError(rpc::ErrorCode::content_modified, "lsp workspace edit",
                                record.path + " was written while the answer was worked out; "
                                              "nothing was changed",
                                "ask again");
        }
    }
}

rpc::MutVal workspace_edit(Service& service, rpc::MutDoc& out, const std::vector<Edit>& edits,
                           const OpenTexts& texts, const std::optional<FileRename>& renamed) {
    texts.check(edits);

    struct File {
        std::optional<std::int64_t> version;
        rpc::MutVal edits;
    };

    std::map<std::string, File> files;
    for (const Edit& edit : edits) {
        const auto [at, first] = files.try_emplace(edit.text.uri, File{edit.text.version, nullptr});
        if (first) {
            at->second.edits = out.array();
        } else if (at->second.version != edit.text.version) {
            throw modified(edit.text.uri);
        }
        rpc::MutVal item = out.object();
        out.set(item, "range",
                range_json(out, *edit.text.locator, edit.span.begin, edit.span.end,
                           service.encoding()));
        out.set(item, "newText", out.string(edit.replacement));
        out.push(at->second.edits, item);
    }
    rpc::MutVal result = out.object();
    if (!service.client().document_changes && !renamed) {
        rpc::MutVal changes = out.object();
        for (const auto& [uri, file] : files) {
            out.set(changes, uri, file.edits);
        }
        out.set(result, "changes", changes);
        return result;
    }
    rpc::MutVal changes = out.array();
    for (const auto& [uri, file] : files) {
        rpc::MutVal document = out.object();
        out.set(document, "uri", out.string(uri));
        out.set(document, "version", file.version ? out.integer(*file.version) : out.null());
        rpc::MutVal change = out.object();
        out.set(change, "textDocument", document);
        out.set(change, "edits", file.edits);
        out.push(changes, change);
    }
    if (renamed) { // the edits are of the file by the name that it has yet
        rpc::MutVal change = out.object();
        out.set(change, "kind", out.string("rename"));
        out.set(change, "oldUri", out.string(renamed->from));
        out.set(change, "newUri", out.string(renamed->to));
        out.push(changes, change);
    }
    out.set(result, "documentChanges", changes);
    return result;
}

} // namespace ulsp::lsp::detail
