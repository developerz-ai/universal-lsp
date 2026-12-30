// workspace/willRenameFiles: before an editor moves files, the edits that keep the imports on them
// (engine/edit/move_plan.hpp, which the MCP tool `rename` of a path makes too). The editor moves
// the files itself, whatever is answered: what is not certain is left, and said in a message.
#include "engine/core/count.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_plan.hpp"
#include "engine/lsp/uri.hpp"
#include "lsp/features.hpp"
#include "lsp/navigation.hpp"
#include "lsp/workspace_edit.hpp"

#include <algorithm>
#include <map>
#include <set>

namespace ulsp::lsp::detail {
namespace {

/// The moves of one request inside one folder.
struct Moves {
    FolderPtr folder;
    edit::MoveRequest request;
};

std::optional<Folders::Hit> located(Service& service, std::string_view uri) {
    const auto path = uri_to_path(uri);
    if (!path) {
        return std::nullopt;
    }
    std::error_code ec; // the new place is not there yet, nor may its directory be
    const auto canonical = std::filesystem::weakly_canonical(*path, ec);
    return ec ? std::nullopt : service.folders().locate(canonical);
}

/// By folder. One that goes from a folder to another is in no index as a move, and is left out.
std::vector<Moves> moves_of(Service& service, const rpc::RequestContext& context) {
    std::vector<Moves> out;
    for (const auto& file : context.params().require("files").elements()) {
        const auto from = located(service, file.require("oldUri").as_string());
        const auto to = located(service, file.require("newUri").as_string());
        if (!from || !to || from->folder != to->folder || from->relative == to->relative ||
            from->relative.empty() || to->relative.empty()) {
            continue;
        }
        auto at = std::ranges::find(out, from->folder, &Moves::folder);
        if (at == out.end()) {
            at = out.insert(out.end(), {from->folder, {}});
        }
        at->request.moves.push_back({from->relative, to->relative});
    }
    return out;
}

void show(Service& service, const std::string& message) {
    constexpr std::int64_t warning = 2;
    rpc::MutDoc out;
    rpc::MutVal params = out.object();
    out.set(params, "type", out.integer(warning));
    out.set(params, "message", out.string("ulsp: " + message));
    service.server().notify("window/showMessage", out, params);
}

/// What the plan did not write, for a person.
std::string left_open(const indexer::IndexSnapshot& snap, const edit::MovePlan& plan) {
    constexpr std::size_t listed = 5;
    std::string out =
        core::counted(plan.open.size(), "import") + " cannot be followed to where the file goes: ";
    for (std::size_t i = 0; i < std::min(plan.open.size(), listed); ++i) {
        const auto& each = plan.open[i];
        out +=
            (i == 0 ? "" : ", ") + snap.files()[each.file]->path + ":" + std::to_string(each.line);
    }
    return out + (plan.open.size() > listed ? " and more" : "");
}

/// The edits of one folder, added to `edits`.
void plan_folder(Service& service, Places& places, const Moves& moves, std::vector<Edit>& edits,
                 const std::stop_token& stop) {
    const auto snap = moves.folder->snapshot(stop);
    if (!snap) {
        return;
    }
    const auto view = [&](std::uint32_t file) {
        auto open = service.documents().find_path(moves.folder->root /
                                                  core::path_from_utf8(snap->files()[file]->path));
        return open && open->language() != nullptr ? open : ViewPtr{};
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
        .enough_told = {}};
    const auto plan = edit::plan_move(*snap, moves.folder->root, moves.request, sources);
    if (stop.stop_requested()) {
        throw core::Cancelled("lsp willRenameFiles", "stopped while the imports were read",
                              "none: the request was cancelled");
    }
    if (plan.refusal) {
        show(service,
             plan.refusal->problem + ". Imports are left as they are: " + plan.refusal->fix);
        return;
    }
    if (plan.drifted) {
        throw rpc::RpcError(rpc::ErrorCode::content_modified, "lsp willRenameFiles",
                            snap->files()[*plan.drifted]->path +
                                " was written while the imports were read",
                            "ask again");
    }
    for (const auto& file : plan.files) {
        const auto at = text(file.file);
        for (const auto& edit : at ? file.edits : std::vector<edit::TextEdit>{}) {
            edits.push_back({*at, {edit.begin, edit.end}, edit.text});
        }
    }
    if (!plan.open.empty()) {
        show(service, left_open(*snap, plan));
    }
}

rpc::MutVal will_rename(Service& service, rpc::RequestContext& context) {
    Places places(service);
    std::vector<Edit> edits;
    for (const auto& moves : moves_of(service, context)) {
        plan_folder(service, places, moves, edits, context.stop());
    }
    return edits.empty() ? context.out().null() : workspace_edit(service, context.out(), edits);
}

/// `**/*.{js,ts,...}`: the files whose imports are followed, and what those import by a path.
std::string moved_files_glob(const analysis::parse::LanguageRegistry& languages) {
    std::set<std::string> endings{"json"};
    for (const auto& language : languages.languages()) {
        if (edit::imports_files(language->id())) {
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
