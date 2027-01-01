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

/// Of Rust's `mod title;`, `row`, whose file does not move alone.
OwnFile stopped_by(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                   const indexer::ModuleFile& its, const Keep& keep) {
    const auto& path = snap.files()[snap.row_file(row)]->path;
    const auto& name = snap.files()[snap.row_file(row)]->extracted->surface().defs.name_range;
    const auto line = name[snap.row_def(row)].start_line + 1;
    OwnFile out{.file = snap.row_file(row), .to = {}, .reason = {}, .lines = {}};
    out.lines = "its file is found by its name: rename " +
                (its.file ? snap.files()[*its.file]->path +
                                ", with the folder that is called after it and each other `mod` "
                                "that declares it, "
                          : "it, which none here is known to be, ") +
                "in the same change\n";
    if (!keep.names(path, line)) {
        out.reason = its.file
                         ? "more than one file has to be renamed with it, which this does not"
                         : "its file has to be renamed with it, and none here is known to be it";
        out.lines += "fix: list the line of the definition in keep, \"" + path + ":" +
                     std::to_string(line) +
                     "\": then the names are written, and the rest is yours to do\n";
    }
    return out;
}

} // namespace

OwnFile own_file_after(const indexer::IndexSnapshot& snap, analysis::index::Row row,
                       const std::string& new_name, const Keep& keep) {
    if (const auto its = indexer::module_file(snap, row)) {
        return its->alone && its->file
                   ? OwnFile{*its->file,
                             indexer::module_path(snap.files()[*its->file]->path, new_name),
                             {},
                             {}}
                   : stopped_by(snap, row, *its, keep);
    }
    const auto& record = *snap.files()[snap.row_file(row)];
    const auto& path = record.path;
    OwnFile out{.file = snap.row_file(row), .to = {}, .reason = {}, .lines = {}};
    out.to =
        indexer::java_file_after(record.extracted->surface(), snap.row_def(row), path, new_name);
    if (!out.to.empty()) {
        return out;
    }
    if (indexer::loaded_by_its_file(snap, row)) {
        out.lines = "its file is found by its name: rename " + path + " in the same change\n";
    } else if (snap.symbols().language(row) == "php" && has_its_name(snap, row, ".php")) {
        out.lines = "its file is called after it: where an autoloader finds it by that (PSR-4), "
                    "rename " +
                    path + " in the same change\n";
    }
    return out;
}

} // namespace ulsp::mcp::detail
