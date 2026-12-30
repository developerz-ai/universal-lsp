#include "lsp/workspace_edit.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>

namespace ulsp::lsp::detail {

rpc::MutVal workspace_edit(Service& service, rpc::MutDoc& out, const std::vector<Edit>& edits) {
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
            throw rpc::RpcError(rpc::ErrorCode::content_modified, "lsp workspace edit",
                                edit.text.uri + " was edited while the answer was worked out; "
                                                "nothing was changed",
                                "ask again");
        }
        rpc::MutVal item = out.object();
        out.set(item, "range",
                range_json(out, *edit.text.locator, edit.span.begin, edit.span.end,
                           service.encoding()));
        out.set(item, "newText", out.string(edit.replacement));
        out.push(at->second.edits, item);
    }
    rpc::MutVal result = out.object();
    if (!service.client().document_changes) {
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
    out.set(result, "documentChanges", changes);
    return result;
}

} // namespace ulsp::lsp::detail
