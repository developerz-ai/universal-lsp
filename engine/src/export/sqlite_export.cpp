#include "engine/export/sqlite_export.hpp"

#include "engine/core/owned_file.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/index/queries.hpp"
#include "engine/version.h"

#include <sqlite3.h>

#include <memory>
#include <string>
#include <system_error>

namespace ulsp::exporter {
namespace {

namespace fs = std::filesystem;

void require_absent(const fs::path& path) {
    std::error_code ec;
    const fs::file_status state = fs::symlink_status(path, ec);
    if (ec == std::errc::no_such_file_or_directory) {
        return;
    }
    if (ec) {
        throw core::IoError("exporter::sqlite",
                            path.string() + ": cannot inspect it (" + ec.message() + ")",
                            "choose a new database path with no SQLite sidecars");
    }
    if (fs::exists(state)) {
        throw core::FileExists("exporter::sqlite", path.string() + " already exists",
                               "choose a new database path with no SQLite sidecars");
    }
}

void require_no_sidecars(const fs::path& file) {
    for (const char* suffix : {"-journal", "-wal", "-shm"}) {
        fs::path sidecar = file;
        sidecar += suffix;
        require_absent(sidecar);
    }
}

[[noreturn]] void fail(sqlite3* db, const fs::path& file, const std::string& what) {
    throw core::IoError("exporter::sqlite",
                        file.string() + ": " + what + ": " +
                            (db != nullptr ? sqlite3_errmsg(db) : "out of memory"),
                        "check the directory is writable and the disk has space");
}

struct CloseDb {
    void operator()(sqlite3* db) const noexcept { sqlite3_close(db); }
};

struct Finalize {
    void operator()(sqlite3_stmt* s) const noexcept { sqlite3_finalize(s); }
};

using Db = std::unique_ptr<sqlite3, CloseDb>;
using Stmt = std::unique_ptr<sqlite3_stmt, Finalize>;

class Writer {
public:
    explicit Writer(const fs::path& file) : file_(file) {
        sqlite3* raw = nullptr;
        // SQLite takes UTF-8 on every platform; a narrow path() would use the
        // Windows code page.
        const auto utf8 = file.u8string();
        const std::string name(reinterpret_cast<const char*>(utf8.data()), utf8.size());
        const int rc = sqlite3_open_v2(name.c_str(), &raw,
                                       SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
        db_.reset(raw);
        if (rc != SQLITE_OK) {
            fail(raw, file_, "cannot create the database");
        }
    }

    void exec(const char* sql) {
        if (sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
            fail(db_.get(), file_, std::string("cannot run `") + sql + "`");
        }
    }

    Stmt prepare(const char* sql) {
        sqlite3_stmt* raw = nullptr;
        if (sqlite3_prepare_v2(db_.get(), sql, -1, &raw, nullptr) != SQLITE_OK) {
            fail(db_.get(), file_, std::string("cannot prepare `") + sql + "`");
        }
        return Stmt(raw);
    }

    void text(sqlite3_stmt* s, int column, std::string_view value) {
        check(sqlite3_bind_text(s, column, value.data(), static_cast<int>(value.size()),
                                SQLITE_TRANSIENT));
    }

    void integer(sqlite3_stmt* s, int column, std::int64_t value) {
        check(sqlite3_bind_int64(s, column, value));
    }

    void step(sqlite3_stmt* s) {
        if (sqlite3_step(s) != SQLITE_DONE) {
            fail(db_.get(), file_, "cannot insert a row");
        }
        sqlite3_reset(s);
    }

    void close() {
        if (sqlite3_close(db_.release()) != SQLITE_OK) {
            fail(nullptr, file_, "cannot close the database");
        }
    }

private:
    void check(int rc) {
        if (rc != SQLITE_OK) {
            fail(db_.get(), file_, "cannot bind a value");
        }
    }

    fs::path file_;
    Db db_;
};

void write(const indexer::IndexSnapshot& snap, const fs::path& root, const fs::path& file,
           indexer::ExportCounts& counts) {
    Writer w(file);
    w.exec("PRAGMA journal_mode=OFF; PRAGMA synchronous=OFF; BEGIN;");
    w.exec("CREATE TABLE meta(key TEXT PRIMARY KEY, value TEXT);"
           "CREATE TABLE files(path TEXT PRIMARY KEY, language TEXT);"
           "CREATE TABLE nodes(id INTEGER PRIMARY KEY, kind TEXT, name TEXT, path TEXT,"
           " line INTEGER, end_line INTEGER, handle TEXT);"
           "CREATE TABLE edges(src INTEGER, dst INTEGER, kind TEXT, provenance TEXT,"
           " candidates INTEGER, certain INTEGER);");
    {
        auto meta = w.prepare("INSERT INTO meta VALUES(?, ?)");
        for (const auto& [key, value] :
             {std::pair<std::string, std::string>{"ulsp_version", std::string(version_string())},
              {"epoch", std::to_string(snap.status().epoch)},
              {"root", root.generic_string()}}) {
            w.text(meta.get(), 1, key);
            w.text(meta.get(), 2, value);
            w.step(meta.get());
        }
    }
    {
        auto files = w.prepare("INSERT INTO files VALUES(?, ?)");
        for (const auto& rec : snap.files()) {
            w.text(files.get(), 1, rec->path);
            w.text(files.get(), 2, rec->extracted ? rec->extracted->facts().language : "config");
            w.step(files.get());
        }
    }
    auto nodes = w.prepare("INSERT INTO nodes VALUES(?, ?, ?, ?, ?, ?, ?)");
    auto edges = w.prepare("INSERT INTO edges VALUES(?, ?, ?, ?, ?, ?)");
    const auto& g = snap.graph();
    for (std::uint32_t n = 0; n < g.size(); ++n) {
        if (!g.live(n)) {
            continue;
        }
        const auto v = indexer::view(snap, n);
        w.integer(nodes.get(), 1, n);
        w.text(nodes.get(), 2, v.kind);
        w.text(nodes.get(), 3, v.name);
        w.text(nodes.get(), 4, v.path);
        w.integer(nodes.get(), 5, v.line);
        w.integer(nodes.get(), 6, v.end_line);
        w.text(nodes.get(), 7, v.row ? indexer::symbol_handle(snap, *v.row) : "");
        w.step(nodes.get());
        ++counts.nodes;
        for (const auto& e : g.out(n)) {
            w.integer(edges.get(), 1, n);
            w.integer(edges.get(), 2, e.node);
            w.text(edges.get(), 3, analysis::graph::to_string(e.kind));
            w.text(
                edges.get(), 4,
                analysis::graph::to_string(analysis::graph::told_provenance(e.kind, e.provenance)));
            w.integer(edges.get(), 5, e.candidates);
            w.integer(edges.get(), 6, indexer::certain(e) ? 1 : 0);
            w.step(edges.get());
            ++counts.edges;
        }
    }
    nodes.reset();
    edges.reset();
    w.exec("CREATE INDEX nodes_name ON nodes(name); CREATE INDEX nodes_path ON nodes(path);"
           "CREATE INDEX edges_src ON edges(src); CREATE INDEX edges_dst ON edges(dst);"
           "COMMIT;");
    w.close();
}

} // namespace

indexer::ExportCounts export_sqlite(const indexer::IndexSnapshot& snap, const fs::path& root,
                                    const fs::path& file) {
    // Never over an existing database: a connection to it (or its journal)
    // would go on writing to the replaced file. The new one is published with
    // a no-clobber operation, so a file created meanwhile is preserved.
    // Staged in a directory this call created: nothing already beside `file`
    // (a user's `graph.db.tmp`, another export's staging) is touched.
    require_absent(file);
    require_no_sidecars(file);
    const core::PrivateDir staging(file.parent_path(), ".ulsp-export-");
    const fs::path db = staging.path() / "export.db";
    indexer::ExportCounts counts;
    write(snap, root, db, counts);
    require_no_sidecars(staging.path().parent_path() / file.filename());
    staging.publish_new(db.filename(), file.filename());
    return counts;
}

} // namespace ulsp::exporter
