// Getting data out and in (plan 101 slice 21, F11-F14): `ulsp export`
// (JSONL, GraphML, SCIP), `ulsp import --scip` (measure the graph against a
// precise index), and the `ingest-*` verbs that store piped git history and
// profiles beside the index. The engine reads text; it runs neither git nor a
// profiler (ADR 0017).
#include "cli/verbs.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/private_dir.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/export/sqlite_export.hpp"
#include "engine/index/export.hpp"
#include "engine/index/history.hpp"
#include "engine/index/scip_import.hpp"

#include <fstream>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

fs::path output_path(const Session& s, const std::string& out) {
    fs::path p = out;
    return p.is_relative() ? s.env().cwd / p : p;
}

std::string input_of(const Session& s, std::size_t operand = 0) {
    return s.read_input(s.args().positional.size() <= operand ? "-" : s.args().positional[operand]);
}

/// The workspace root relative to its git work tree ('/'-terminated; "" when
/// they coincide or there is no git): git prints paths from the work tree root.
std::string repo_prefix(const Session& s, const indexer::WorkspaceIndex& index) {
    const auto* ws = index.workspace();
    if (ws == nullptr) {
        return "";
    }
    const auto& git = ws->git();
    if (!git) {
        return "";
    }
    const std::string rel = core::path_to_utf8(s.root().lexically_relative(git->work_root));
    return rel.empty() || rel == "." ? "" : rel + "/";
}

} // namespace

Answer verb_export(Session& s) {
    const bool jsonl = s.args().has("--jsonl");
    const bool graphml = s.args().has("--graphml");
    const bool scip = s.args().has("--scip");
    const bool sqlite = s.args().has("--sqlite");
    if (static_cast<int>(jsonl) + static_cast<int>(graphml) + static_cast<int>(scip) +
            static_cast<int>(sqlite) !=
        1) {
        throw UsageError("`export` takes exactly one format",
                         "pass --jsonl, --graphml, --scip or --sqlite, then the output file");
    }
    if (s.args().positional.size() != 1) {
        throw UsageError("`export` needs one output file", "pass a path, or - for stdout");
    }
    const std::string& out = s.args().positional.front();
    if (sqlite && out == "-") {
        throw UsageError("a SQLite database cannot go to stdout", "pass a file path");
    }
    if (out == "-" && s.json()) {
        throw UsageError("`export --json` requires a named output file",
                         "pass a file path or omit --json to stream the export");
    }
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    if (sqlite) {
        const fs::path path = output_path(s, out);
        fs::create_directories(path.parent_path());
        const auto counts = exporter::export_sqlite(*snap, s.root(), path);
        Answer a;
        a.summary = "sqlite: " + std::to_string(counts.nodes) + " nodes, " +
                    std::to_string(counts.edges) + " edges written to " + core::path_to_utf8(path);
        return a;
    }
    const std::string format = jsonl ? "jsonl" : graphml ? "graphml" : "scip";
    // Streamed: the export is never held in memory beside the graph.
    const auto write_to = [&](std::ostream& stream) {
        if (jsonl) {
            return indexer::export_jsonl(*snap, stream);
        }
        if (graphml) {
            return indexer::export_graphml(*snap, stream);
        }
        return indexer::export_scip(*snap, s.root(), stream);
    };
    Answer a;
    if (out == "-") {
        const auto counts = write_to(s.env().out);
        s.env().out.flush();
        if (!s.env().out) {
            throw core::IoError("ulsp export", "cannot write the export to stdout",
                                "check where stdout goes (a full disk, a closed pipe)");
        }
        a.raw = true; // the export is the whole of stdout
        a.summary = format + " written to stdout: " + std::to_string(counts.nodes) + " / " +
                    std::to_string(counts.edges);
        return a;
    }
    const fs::path path = output_path(s, out);
    fs::create_directories(path.parent_path());
    const core::PrivateDir staging(path.parent_path(), ".ulsp-export-");
    const fs::path staged = staging.path() / "export";
    indexer::ExportCounts counts;
    {
        std::ofstream file(staged, std::ios::binary | std::ios::trunc);
        counts = write_to(file);
        file.close();
        if (!file) {
            throw core::IoError("ulsp export", "cannot write " + staged.string(),
                                "check the disk has space");
        }
    }
    staging.publish_new(staged.filename(), path.filename());
    a.summary = scip ? "scip: " + std::to_string(counts.nodes) + " documents, " +
                           std::to_string(counts.edges) + " occurrences"
                     : format + ": " + std::to_string(counts.nodes) + " nodes, " +
                           std::to_string(counts.edges) + " edges";
    auto& d = s.doc();
    d.set(s.data(), "format", d.string(format));
    const auto reported_path = core::path_to_utf8(path);
    d.set(s.data(), "path", d.string(reported_path));
    d.set(s.data(), "nodes", d.integer(static_cast<std::int64_t>(counts.nodes)));
    d.set(s.data(), "edges", d.integer(static_cast<std::int64_t>(counts.edges)));
    a.summary += " written to " + reported_path;
    return a;
}

Answer verb_import(Session& s) {
    const auto file = s.args().value("--scip");
    if (!file || !s.args().positional.empty()) {
        throw UsageError("`import` reads one SCIP index", "run `ulsp import --scip index.scip`");
    }
    const std::string bytes = s.read_input(*file);
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    indexer::ScipComparison c;
    try {
        c = indexer::compare_scip(*snap, s.root(), bytes);
    } catch (const core::Error& e) {
        throw VerbFailure(Exit::usage, *file + " is not a SCIP index: " + e.problem(), e.fix());
    }
    auto& d = s.doc();
    const auto set = [&](const char* key, std::size_t n) {
        d.set(s.data(), key, d.integer(static_cast<std::int64_t>(n)));
    };
    set("documents", c.documents);
    set("documents_indexed", c.documents_indexed);
    set("documents_stale", c.documents_stale);
    set("documents_unverified", c.documents_unverified);
    set("definitions", c.definitions);
    set("definitions_matched", c.definitions_matched);
    set("definitions_positional", c.definitions_positional);
    set("references", c.references);
    set("unverified", c.unverified);
    set("positional_confirmed", c.positional_confirmed);
    set("positional_settled", c.positional_settled);
    set("positional_missing", c.positional_missing);
    set("confirmed", c.confirmed);
    set("settled", c.settled);
    set("missing", c.missing);
    std::string text =
        "documents: " + std::to_string(c.documents_indexed) + " of " + std::to_string(c.documents) +
        " indexed here" +
        (c.documents_stale == 0
             ? std::string()
             : " (" + std::to_string(c.documents_stale) +
                   " skipped: SCIP indexed other source; re-run its indexer on this checkout)") +
        (c.documents_unverified == 0
             ? std::string()
             : " (" + std::to_string(c.documents_unverified) + " without embedded source)") +
        "\ndefinitions: " + std::to_string(c.definitions_matched) + " of " +
        std::to_string(c.definitions) + " source-verified, " +
        std::to_string(c.definitions_positional) + " positional only\n" +
        "references: " + std::to_string(c.references) + "\n" +
        "  proven by our graph: " + std::to_string(c.confirmed) + "\n" +
        "  only guessed (candidate/heuristic; SCIP settles them): " + std::to_string(c.settled) +
        "\n" + "  missing from our graph: " + std::to_string(c.missing) + "\n" +
        "  unverified (reference or definition document lacks embedded source): " +
        std::to_string(c.unverified) + "\n" +
        "    by position only, not proof: " + std::to_string(c.positional_confirmed) +
        " certain, " + std::to_string(c.positional_settled) + " guessed, " +
        std::to_string(c.positional_missing) + " missing\n";
    for (const auto& e : c.settled_examples) {
        text += "settled: " + e + "\n";
    }
    for (const auto& e : c.missing_examples) {
        text += "missing: " + e + "\n";
    }
    Answer a;
    // No comparable reference: no percentage (0 of 0 is not "100% proven").
    const auto comparable = c.references - c.unverified;
    const std::string percent = comparable == 0
                                    ? "no comparable references"
                                    : std::to_string(c.confirmed * 100 / comparable) + "%";
    a.summary = "SCIP: " + std::to_string(c.confirmed) + " of " + std::to_string(comparable) +
                " references proven (" + percent + "), " + std::to_string(c.settled) +
                " guessed, " + std::to_string(c.missing) + " missing, " +
                std::to_string(c.unverified) + " unverified";
    a.text = text + a.summary + "\n";
    return a;
}

Answer verb_ingest_cochange(Session& s) {
    const std::string log = input_of(s);
    auto& index = s.open_for_query();
    const auto snap = index.snapshot();
    s.attach_index(*snap);
    const auto parsed = indexer::parse_cochange(log, *snap, repo_prefix(s, index));
    indexer::History::save(s.cache_dir(), parsed);
    Answer a;
    a.summary = "co-change: " + std::to_string(parsed.commits) + " commits (" +
                std::to_string(parsed.skipped_commits) + " skipped: over " +
                std::to_string(indexer::max_commit_files) + " files), " +
                std::to_string(parsed.pairs.size()) + " file pairs";
    a.exit = parsed.commits == 0 ? Exit::verdict_false : Exit::ok;
    if (parsed.commits == 0) {
        a.next.push_back("git log --format=tformat:%x00%H --name-only --no-color --no-decorate "
                         "-n 2000 | ulsp ingest-cochange");
    }
    return a;
}

Answer verb_ingest_blame(Session& s) {
    const std::string porcelain = input_of(s, 1);
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    Session::require_fresh(*snap);
    const auto& written = s.args().positional.front();
    const auto path = s.workspace_source_path(written);
    const auto file = path ? snap->file_index(*path) : std::nullopt;
    if (!path || !file) {
        throw VerbFailure(Exit::verdict_false,
                          "'" + path.value_or(written) + "' is not an indexed file",
                          "pass the file you blamed: `git blame --line-porcelain f | ulsp "
                          "ingest-blame f`");
    }
    const auto source = core::MappedFile::open(s.root() / core::path_from_utf8(*path));
    if (!source || core::hash128(source.value().view()) != snap->files()[*file]->content) {
        throw VerbFailure(Exit::unusable, "'" + *path + "' does not match its indexed source",
                          "run `ulsp sync`, then generate the blame again");
    }
    std::vector<indexer::Blame> blame;
    try {
        blame = indexer::parse_blame(porcelain, *snap, *file, source.value().view());
    } catch (const core::ConfigError& error) {
        throw VerbFailure(Exit::unusable, error.problem(), error.fix());
    }
    indexer::History::save(s.cache_dir(), blame, *path);
    Answer a;
    a.summary = "blame: " + std::to_string(blame.size()) + " definitions";
    a.exit = blame.empty() ? Exit::verdict_false : Exit::ok;
    if (blame.empty()) {
        a.next.push_back("git blame --line-porcelain <file> | ulsp ingest-blame <file>");
    }
    return a;
}

Answer verb_ingest_profile(Session& s) {
    const std::string folded = input_of(s);
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const auto profile = indexer::parse_folded(folded, *snap);
    indexer::History::save(s.cache_dir(), profile);
    std::string text;
    for (std::size_t i = 0; i < profile.rows.size() && i < 10; ++i) {
        const auto& r = profile.rows[i];
        text += std::to_string(r.total) + " total, " + std::to_string(r.self) + " self  " + r.name +
                " (" + r.path + ") " + r.handle + "\n";
    }
    Answer a;
    a.summary = "profile: " + std::to_string(profile.samples) + " samples, " +
                std::to_string(profile.rows.size()) + " definitions, " +
                std::to_string(profile.unmapped) + " samples outside the workspace";
    a.text = text + a.summary + "\n";
    a.exit = profile.rows.empty() ? Exit::verdict_false : Exit::ok;
    return a;
}

} // namespace ulsp::cli
