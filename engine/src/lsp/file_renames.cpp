// workspace/willRenameFiles: before an editor moves files, the edits that keep the imports on them
// (engine/edit/move_plan.hpp, which the MCP tool `rename` of a path makes too). The editor moves
// the files itself, whatever is answered: what is not certain is left, and said in a message.
#include "engine/core/count.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_plan.hpp"
#include "engine/index/unread_files.hpp"
#include "engine/lsp/uri.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"
#include "lsp/unsaved_documents.hpp"
#include "lsp/workspace_edit.hpp"

#include <algorithm>
#include <cstdint>
#include <set>

namespace ulsp::lsp::detail {
namespace {

/// The moves of one request inside one folder.
struct Moves {
    FolderPtr folder;
    edit::MoveRequest request;
};

bool is_link(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_symlink(std::filesystem::symlink_status(path, ec));
}

/// Where the entry at `uri` is: of a symbolic link its own place, for the link moves and what it
/// leads to stays.
std::optional<Folders::Hit> located(Service& service, std::string_view uri) {
    auto path = uri_to_path(uri);
    if (!path) {
        return std::nullopt;
    }
    if (!path->has_filename()) { // `file:///w/src/`
        path = path->parent_path();
    }
    std::error_code ec; // the new place is not there yet, nor may its directory be
    const auto canonical =
        is_link(*path)
            ? std::filesystem::weakly_canonical(path->parent_path(), ec) / path->filename()
            : std::filesystem::weakly_canonical(*path, ec);
    return ec ? std::nullopt : service.folders().locate(canonical);
}

constexpr std::size_t most_named = 5;

/// `names(i)` of the first of `count`, for a person.
template <class Name>
std::string some_of(std::size_t count, const Name& name) {
    std::string out;
    for (std::size_t i = 0; i < std::min(count, most_named); ++i) {
        out += (i == 0 ? "" : ", ") + name(i);
    }
    return out + (count > most_named ? " and " + std::to_string(count - most_named) + " more" : "");
}

/// MessageType of the protocol.
enum class Tone : std::uint8_t { warning = 2, info = 3 };

void show(Service& service, Tone tone, const std::string& message) {
    rpc::MutDoc out;
    rpc::MutVal params = out.object();
    out.set(params, "type", out.integer(static_cast<std::int64_t>(tone)));
    out.set(params, "message", out.string("ulsp: " + message));
    service.server().notify("window/showMessage", out, params);
}

/// By folder. What goes from one to another, or in or out of all of them, is a move in no index:
/// it is said.
std::vector<Moves> moves_of(Service& service, const rpc::RequestContext& context) {
    std::vector<Moves> out;
    std::vector<std::string> across;
    for (const auto& file : context.params().require("files").elements()) {
        const auto old_uri = file.require("oldUri").as_string();
        const auto from = located(service, old_uri);
        const auto to = located(service, file.require("newUri").as_string());
        if (!from && !to) {
            continue; // of no folder here
        }
        if (!from || !to || from->folder != to->folder) {
            across.emplace_back(from ? from->relative : old_uri);
            continue;
        }
        if (from->relative == to->relative || from->relative.empty() || to->relative.empty()) {
            continue;
        }
        auto at = std::ranges::find(out, from->folder, &Moves::folder);
        if (at == out.end()) {
            at = out.insert(out.end(), {from->folder, {}});
        }
        at->request.moves.push_back({from->relative, to->relative});
        const auto old = from->folder->root / core::path_from_utf8(from->relative);
        std::error_code ec;
        if (is_link(old) && !std::filesystem::is_directory(old, ec)) {
            at->request.beside.push_back(from->relative); // no index has it, and an import may
        }
    }
    if (!across.empty()) {
        show(service, Tone::warning,
             some_of(across.size(), [&](std::size_t i) { return across[i]; }) +
                 (across.size() == 1 ? " leaves or enters" : " leave or enter") +
                 " a folder of the workspace: imports are not followed across, and left as they "
                 "are");
    }
    return out;
}

/// The open documents of `folder` that `snap` has no file of, never saved, deleted, or ignored:
/// those with imports, and what `moves`, whose place may say what it declares.
std::vector<Unsaved> documents_beside(Service& service, const FolderPtr& folder,
                                      const indexer::IndexSnapshot& snap,
                                      const std::vector<edit::PathMove>& moves) {
    std::vector<Unsaved> out;
    for (const ViewPtr& view : service.documents().all()) {
        const auto* language = view->language();
        const auto& path = view->path();
        if (!path || language == nullptr || snap.languages().find(language->id()) == nullptr) {
            continue;
        }
        auto hit = service.folders().locate(*path);
        if (hit && hit->folder == folder && !snap.file_index(hit->relative) &&
            (edit::imports_files(language->id()) ||
             edit::path_after(moves, hit->relative) != hit->relative)) {
            out.push_back({view, std::move(hit->relative), std::nullopt});
        }
    }
    return out;
}

/// The edits of one folder, added to `edits`.
bool plan_folder(Service& service, Places& places, Moves& moves, std::vector<Edit>& edits,
                 const std::stop_token& stop) {
    const auto snap = moves.folder->snapshot(stop);
    if (!snap) {
        return true;
    }
    const auto drafts = documents_beside(service, moves.folder, *snap, moves.request.moves);
    for (const auto& each : drafts) {
        moves.request.drafts.push_back({each.relative, &each.view->facts(stop), each.view->text()});
    }
    // `3 imports ...: src/a.ts:1, src/b.ts:4`.
    const auto places_of = [&](const std::vector<edit::OpenImport>& imports,
                               const std::string& what) {
        const auto indexed = snap->files().size();
        return core::counted(imports.size(), "import") + " " + what + ": " +
               some_of(imports.size(), [&](std::size_t i) {
                   const std::size_t file = imports[i].file;
                   return (file < indexed ? snap->files()[file]->path
                                          : drafts[file - indexed].relative) +
                          ":" + std::to_string(imports[i].line);
               });
    };
    const auto view = [&](std::uint32_t file) {
        const auto& record = *snap->files()[file];
        auto open = open_view(service, *moves.folder, record.path);
        // One that was made text alone, minified or binary, has no import where the index had it.
        const bool its = open && (open->language() != nullptr || open->content() != record.content);
        return its ? open : ViewPtr{};
    };
    const auto text = [&](std::uint32_t file) -> std::optional<Places::Text> {
        const auto& record = *snap->files()[file];
        auto found = places.file(*moves.folder, record.path);
        const bool same =
            found && (found->version || core::hash128(found->locator->text()) == record.content);
        return same ? found : std::nullopt;
    };
    std::vector<ViewPtr> read; // the plan borrows their facts
    const edit::MoveSources sources{
        .facts = [&](std::uint32_t file) -> const FileFacts& {
            if (auto open = view(file)) {
                read.push_back(std::move(open));
                return read.back()->facts(stop);
            }
            return snap->files()[file]->extracted->surface();
        },
        .text = [&](std::uint32_t file) -> std::optional<std::string> {
            const auto found = text(file);
            return found ? std::optional(std::string(found->locator->text())) : std::nullopt;
        },
        .expired = [&] { return stop.stop_requested(); },
        .enough_told = {},
        .open_text = [&](std::string_view path) -> std::optional<std::string> {
            const auto open = open_view(service, *moves.folder, path);
            return open ? std::optional(std::string(open->text())) : std::nullopt;
        }};
    const auto plan = edit::plan_move(*snap, moves.folder->root, moves.request, sources);
    if (stop.stop_requested()) {
        throw core::Cancelled("lsp willRenameFiles", "stopped while the imports were read",
                              "none: the request was cancelled");
    }
    if (plan.refusal) {
        show(service, Tone::warning,
             plan.refusal->problem + ". No rename edits were returned: " + plan.refusal->fix);
        return false;
    }
    if (plan.drifted) {
        throw rpc::RpcError(rpc::ErrorCode::content_modified, "lsp willRenameFiles",
                            snap->files()[*plan.drifted]->path +
                                " was written while the imports were read",
                            "ask again");
    }
    for (const auto& file : plan.path_edits) {
        const auto at = places.file(*moves.folder, file.path);
        if (!at || at->locator->text() != file.text) {
            throw rpc::RpcError(rpc::ErrorCode::content_modified, "lsp willRenameFiles",
                                file.path + " changed while its paths were read", "ask again");
        }
        for (const auto& edit : file.edits) {
            edits.push_back({*at, {edit.begin, edit.end}, edit.text});
        }
    }
    for (const auto& file : plan.files) {
        const auto indexed = snap->files().size();
        const auto at = file.file < indexed
                            ? text(file.file)
                            : std::optional(places.doc(drafts[file.file - indexed].view));
        if (at) {
            for (const auto& edit : file.edits) {
                edits.push_back({*at, {edit.begin, edit.end}, edit.text});
            }
        }
    }
    for (const auto& move : moves.request.moves) {
        // A script that imports it is right without them. Whoever reads the types is not.
        const auto beside = edit::declarations_of(move.from);
        if (snap->file_index(move.from) && !beside.empty() && snap->file_index(beside) &&
            edit::path_after(moves.request.moves, beside) == beside) {
            show(service, Tone::warning,
                 beside + " has the declarations of " + move.from + ", and stays: move it too");
        }
    }
    if (!plan.open.empty()) {
        show(service, Tone::warning,
             places_of(plan.open, "cannot be followed to where the file goes"));
    }
    if (!plan.may_be.empty()) {
        show(service, Tone::info,
             places_of(plan.may_be, "nothing here can place, and may be of what moves"));
    }
    if (!plan.not_read.empty()) {
        show(service, Tone::info,
             core::counted(plan.not_read.size(), "file") +
                 (plan.not_read.size() == 1 ? " was" : " were") +
                 " not read, and may import what moves: " +
                 some_of(plan.not_read.size(), [&](std::size_t i) {
                     return plan.not_read[i].path + " (" + plan.not_read[i].code + ")";
                 }));
    }
    if (const auto& shut = snap->status().unreadable; shut != nullptr) {
        show(service, Tone::warning,
             core::counted(shut->size(), "path") + " cannot be read, and may import what moves: " +
                 some_of(shut->size(), [&](std::size_t i) {
                     return (*shut)[i].path + " (" + (*shut)[i].reason + ")";
                 }));
    }
    for (const auto& change : plan.changes) {
        show(service, Tone::warning, change);
    }
    if (!plan.own.empty()) {
        show(service, Tone::warning,
             core::counted(plan.own.size(), "path") + " in what moves " +
                 (plan.own.size() == 1 ? "leads" : "lead") +
                 " elsewhere from the new place: " + some_of(plan.own.size(), [&](std::size_t i) {
                     return plan.own[i].path + ":" + std::to_string(plan.own[i].line);
                 }));
    }
    if (!plan.ahead.empty()) {
        show(service, Tone::info,
             places_of(plan.ahead, "that led nowhere will lead to the moved file"));
    }
    return true;
}

rpc::MutVal will_rename(Service& service, rpc::RequestContext& context) {
    const OpenTexts texts(service.documents());
    Places places(service);
    std::vector<Edit> edits;
    for (auto& moves : moves_of(service, context)) {
        if (!plan_folder(service, places, moves, edits, context.stop())) {
            edits.clear();
            break;
        }
    }
    if (edits.empty()) {
        texts.check(); // an import may have been typed behind the look at its document
        return context.out().null();
    }
    return workspace_edit(service, context.out(), edits, texts);
}

/// `**/*.{js,ts,...}`: the files whose imports are followed, what those import by a path, and the
/// files of which a person has to hear that nothing follows them.
std::string moved_files_glob(const analysis::parse::LanguageRegistry& languages) {
    std::set<std::string> endings{"json"};
    for (const auto& language : languages.languages()) {
        if (edit::imports_files(language->id()) || edit::declares_by_place(language->id())) {
            for (const auto& ending : language->spec().extensions) {
                endings.insert(ending.substr(1));
            }
        }
    }
    std::string out;
    for (const auto& ending : endings) {
        out += (out.empty() ? "**/*.{" : ",") + ending;
    }
    return out + "}";
}

} // namespace

void advertise_file_renames(const Service& service, rpc::MutDoc& out, rpc::MutVal capabilities) {
    const auto filter = [&](const std::string& glob, std::string_view matches) {
        rpc::MutVal pattern = out.object();
        out.set(pattern, "glob", out.string(glob));
        out.set(pattern, "matches", out.string(matches));
        rpc::MutVal one = out.object();
        out.set(one, "scheme", out.string("file"));
        out.set(one, "pattern", pattern);
        return one;
    };
    rpc::MutVal filters = out.array();
    out.push(filters, filter(moved_files_glob(*service.languages_of(std::nullopt)), "file"));
    out.push(filters, filter("**", "folder"));
    rpc::MutVal registered = out.object();
    out.set(registered, "filters", filters);
    rpc::MutVal operations = out.object();
    out.set(operations, "willRename", registered);
    out.set(rpc::MutDoc::field(capabilities, "workspace"), "fileOperations", operations);
}

void register_file_renames(Service& service, rpc::Dispatcher& dispatcher) {
    service.add_workspace_request(
        dispatcher, "workspace/willRenameFiles",
        [&service](rpc::RequestContext& c) { return will_rename(service, c); });
}

} // namespace ulsp::lsp::detail
