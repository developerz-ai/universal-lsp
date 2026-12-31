#include "mcp/tools/rename_own_file.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "engine/index/name_family.hpp"
#include "index/module_file.hpp"

#include <string_view>

namespace ulsp::mcp::detail {
namespace {

/// Whether `row` is a type of its file's top, and that is called `<name><ending>`.
bool has_its_name(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                  std::string_view ending) {
    const auto& record = *snap.files()[snap.row_file(row)];
    const auto& defs = record.extracted->surface().defs;
    const auto def = snap.row_def(row);
    const auto around = defs.parent[def];
    const std::string_view path = record.path;
    const auto file = path.substr(path.rfind('/') + 1); // npos + 1 is 0
    return analysis::extract::names_type(defs.kind[def]) &&
           (around == analysis::extract::kNone ||
            defs.kind[around] == analysis::extract::DefKind::module) &&
           file == std::string(snap.symbols().name(row)).append(ending);
}

} // namespace

OwnFile own_file_after(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                       const std::string& new_name) {
    const auto file = snap.row_file(row);
    if (const auto its = indexer::module_file(snap, row); its && its->alone) {
        return {its->file, indexer::module_path(snap.files()[its->file]->path, new_name)};
    }
    const auto& record = *snap.files()[file];
    const bool open = record.extracted->surface().defs.visibility[snap.row_def(row)] ==
                      analysis::extract::Visibility::public_;
    if (snap.symbols().language(row) != "java" || !open || !has_its_name(snap, row, ".java")) {
        return {file, {}};
    }
    return {file, record.path.substr(0, record.path.rfind('/') + 1) + new_name + ".java"};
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
