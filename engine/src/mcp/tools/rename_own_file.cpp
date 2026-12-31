#include "mcp/tools/rename_own_file.hpp"

#include "engine/index/name_family.hpp"
#include "index/module_file.hpp"
#include "index/own_file.hpp"

#include <string_view>

namespace ulsp::mcp::detail {
namespace {

/// Whether the file of `row` is called `<name><ending>` after it.
bool has_its_name(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                  std::string_view ending) {
    const auto& record = *snap.files()[snap.row_file(row)];
    return indexer::has_its_name(record.extracted->surface(), snap.row_def(row), record.path,
                                 ending);
}

} // namespace

OwnFile own_file_after(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                       const std::string& new_name) {
    const auto file = snap.row_file(row);
    if (const auto its = indexer::module_file(snap, row); its && its->alone) {
        return {its->file, indexer::module_path(snap.files()[its->file]->path, new_name)};
    }
    const auto& record = *snap.files()[file];
    return {file, indexer::java_file_after(record.extracted->surface(), snap.row_def(row),
                                           record.path, new_name)};
}

std::string own_file_line(const indexer::IndexSnapshot& snap, analysis::index::Row row) {
    const auto& path = snap.files()[snap.row_file(row)]->path;
    if (indexer::loaded_by_its_file(snap, row)) {
        return "its file is found by its name: rename " + path + " in the same change\n";
    }
    if (const auto its = indexer::module_file(snap, row); its && !its->alone) {
        return "its file is found by its name: rename " + snap.files()[its->file]->path +
               ", with the folder that is called after it and each other `mod` that declares it, "
               "in the same change\n";
    }
    return snap.symbols().language(row) == "php" && has_its_name(snap, row, ".php")
               ? "its file is called after it: where an autoloader finds it by that (PSR-4), "
                 "rename " +
                     path + " in the same change\n"
               : std::string();
}

} // namespace ulsp::mcp::detail
