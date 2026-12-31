#include "lsp/rename_own_file.hpp"

#include "engine/core/path_encoding.hpp"
#include "engine/lsp/uri.hpp"
#include "index/own_file.hpp"
#include "lsp/rename_refusals.hpp"

#include <filesystem>
#include <system_error>
#include <utility>

namespace ulsp::lsp::detail {
namespace {

/// Whether `path` is something already that is not `own` by another spelling: `till.java` is
/// `Till.java` to a file system that goes by no case. A link to `own` is another entry of the
/// directory.
bool taken(const std::filesystem::path& path, const std::filesystem::path& own) {
    std::error_code ec;
    if (!std::filesystem::exists(std::filesystem::symlink_status(path, ec))) {
        return false;
    }
    if (!std::filesystem::equivalent(path, own, ec)) {
        return true;
    }
    std::filesystem::directory_iterator entry(path.parent_path(), ec);
    for (; !ec && entry != std::filesystem::directory_iterator(); entry.increment(ec)) {
        if (entry->path().filename() == path.filename()) {
            return true;
        }
    }
    return static_cast<bool>(ec);
}

} // namespace

std::optional<FileRename> rename_own_file(Service& service, Places& places, const Symbol& symbol,
                                          const std::string& new_name,
                                          const std::stop_token& stop) {
    const auto at = place(places, symbol, stop);
    if (!at || at->facts == nullptr || at->def == kNone) {
        return std::nullopt;
    }
    const auto path = uri_to_path(at->text.uri);
    if (!path) {
        return std::nullopt;
    }
    const auto own = core::path_to_utf8(path->filename());
    const auto name = indexer::java_file_after(*at->facts, at->def, own, new_name);
    if (name.empty()) {
        return std::nullopt;
    }
    const auto refused = [&](const std::string& why, std::string fix) {
        refuse("rename of `" + symbol.name +
                   "` refused: a public type of Java is in a file of its "
                   "name, so " +
                   own + " has to be " + name + " then, " + why + "; nothing was changed",
               std::move(fix));
    };
    const auto to = path->parent_path() / core::path_from_utf8(name);
    std::error_code ec;
    if (!std::filesystem::exists(*path, ec)) {
        refused("and is not saved yet", "save the file and retry");
    }
    if (service.documents().find_path(to) || taken(to, *path)) {
        refused("and there is one of that name", "choose another name, or move that file first");
    }
    if (!service.client().renames_files) {
        refused("and this client does not say that it renames files "
                "(workspace.workspaceEdit.resourceOperations)",
                "use the MCP rename tool, which renames the file too");
    }
    const auto& from = at->text.uri;
    // The client's own spelling of the directory. A `?` or `#` begins what is of no path.
    const auto old = from.substr(0, from.find_first_of("?#"));
    const auto made = path_to_uri(to);
    return FileRename{from, old.substr(0, old.rfind('/')) + made.substr(made.rfind('/'))};
}

} // namespace ulsp::lsp::detail
