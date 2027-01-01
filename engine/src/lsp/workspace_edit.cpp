#include "lsp/workspace_edit.hpp"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace ulsp::lsp::detail {

namespace {

rpc::RpcError modified(const std::string& uri) {
    return {rpc::ErrorCode::content_modified, "lsp workspace edit",
            uri + " was edited while the answer was worked out; nothing was changed", "ask again"};
}

} // namespace

void OpenTexts::check() const {
    const auto now = documents_.all(); // by URI, as those are
    const auto [one,
                other] = std::ranges::mismatch(begun_, now, [](const ViewPtr& a, const ViewPtr& b) {
        // A save parses the same text again.
        return a->uri() == b->uri() && a->version() == b->version() && a->content() == b->content();
    });
    if (one != begun_.end() || other != now.end()) {
        throw modified(one != begun_.end() ? (*one)->uri() : (*other)->uri());
    }
}

rpc::MutVal workspace_edit(Service& service, rpc::MutDoc& out, const std::vector<Edit>& edits,
                           const OpenTexts& texts, const std::optional<FileRename>& renamed) {
    texts.check();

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
