// Getting data out and in (plan 101 slice 21, F11-F14): `ulsp export`
// (JSONL, GraphML, SCIP), `ulsp import --scip` (measure the graph against a
// precise index), and the `ingest-*` verbs that store piped git history and
// profiles beside the index. The engine reads text; it runs neither git nor a
// profiler (ADR 0017).
#include "cli/verbs.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/export/sqlite_export.hpp"
#include "engine/index/export.hpp"
#include "engine/index/history.hpp"
#include "engine/index/scip_import.hpp"

#include <sstream>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;

fs::path output_path(const Session& s, const std::string& out) {
    fs::path p = out;
    return p.is_relative() ? s.env().cwd / p : p;
}

std::string input_of(const Session& s) {
    return s.read_input(s.args().positional.empty() ? "-" : s.args().positional.front());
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
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    if (sqlite) {
        const fs::path path = output_path(s, out);
        fs::create_directories(path.parent_path());
        const auto counts = exporter::export_sqlite(*snap, s.root(), path);
        Answer a;
        a.summary = "sqlite: " + std::to_string(counts.nodes) + " nodes, " +
                    std::to_string(counts.edges) + " edges written to " + path.string();
        return a;
    }
    std::ostringstream bytes;
    indexer::ExportCounts counts;
    std::string format;
    if (jsonl) {
        counts = indexer::export_jsonl(*snap, bytes);
        format = "jsonl";
    } else if (graphml) {
        counts = indexer::export_graphml(*snap, bytes);
        format = "graphml";
    } else {
        counts = indexer::export_scip(*snap, s.root(), bytes);
        format = "scip";
    }
    Answer a;
    a.summary = scip ? "scip: " + std::to_string(counts.nodes) + " documents, " +
                           std::to_string(counts.edges) + " occurrences"
                     : format + ": " + std::to_string(counts.nodes) + " nodes, " +
                           std::to_string(counts.edges) + " edges";
    if (out == "-") {
        a.raw = true;
        a.text = bytes.str();
        return a;
    }
    const fs::path path = output_path(s, out);
    fs::create_directories(path.parent_path());
    edit::atomic_write(path, bytes.str());
    auto& d = s.doc();
    d.set(s.data(), "format", d.string(format));
    d.set(s.data(), "path", d.string(path.string()));
    d.set(s.data(), "nodes", d.integer(static_cast<std::int64_t>(counts.nodes)));
    d.set(s.data(), "edges", d.integer(static_cast<std::int64_t>(counts.edges)));
    a.summary += " written to " + path.string();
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
        c = indexer::compare_scip(*snap, bytes);
    } catch (const core::Error& e) {
        throw VerbFailure(Exit::usage, *file + " is not a SCIP index: " + e.problem(), e.fix());
    }
    auto& d = s.doc();
    const auto set = [&](const char* key, std::size_t n) {
        d.set(s.data(), key, d.integer(static_cast<std::int64_t>(n)));
    };
    set("documents", c.documents);
    set("documents_indexed", c.documents_indexed);
    set("definitions", c.definitions);
    set("definitions_matched", c.definitions_matched);
    set("references", c.references);
    set("confirmed", c.confirmed);
    set("settled", c.settled);
    set("missing", c.missing);
    std::string text = "documents: " + std::to_string(c.documents_indexed) + " of " +
                       std::to_string(c.documents) + " indexed here\n" +
                       "definitions: " + std::to_string(c.definitions_matched) + " of " +
                       std::to_string(c.definitions) + " inside one of ours\n" +
                       "references: " + std::to_string(c.references) + "\n" +
                       "  proven by our graph: " + std::to_string(c.confirmed) + "\n" +
                       "  only guessed (candidate/heuristic; SCIP settles them): " +
                       std::to_string(c.settled) + "\n" +
                       "  missing from our graph: " + std::to_string(c.missing) + "\n";
    for (const auto& e : c.settled_examples) {
        text += "settled: " + e + "\n";
    }
    for (const auto& e : c.missing_examples) {
        text += "missing: " + e + "\n";
    }
    Answer a;
    const double recall =
        c.references == 0 ? 1.0
                          : static_cast<double>(c.confirmed) / static_cast<double>(c.references);
    a.summary = "SCIP: " + std::to_string(c.confirmed) + " of " + std::to_string(c.references) +
                " references proven (" + std::to_string(static_cast<int>(recall * 100.0)) +
                "%), " + std::to_string(c.settled) + " guessed, " + std::to_string(c.missing) +
                " missing";
    a.text = text + a.summary + "\n";
    return a;
}

Answer verb_ingest_cochange(Session& s) {
    const std::string log = input_of(s);
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const auto parsed = indexer::parse_cochange(log, *snap);
    indexer::History::save(s.cache_dir(), parsed);
    Answer a;
    a.summary = "co-change: " + std::to_string(parsed.commits) + " commits (" +
                std::to_string(parsed.skipped_commits) + " skipped: over " +
                std::to_string(indexer::max_commit_files) + " files), " +
                std::to_string(parsed.pairs.size()) + " file pairs";
    a.exit = parsed.commits == 0 ? Exit::verdict_false : Exit::ok;
    if (parsed.commits == 0) {
        a.next.push_back("git log --name-only --format=%H -n 2000 | ulsp ingest-cochange");
    }
    return a;
}

Answer verb_ingest_blame(Session& s) {
    const std::string porcelain = input_of(s);
    const auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    const auto blame = indexer::parse_blame(porcelain, *snap);
    indexer::History::save(s.cache_dir(), blame);
    Answer a;
    a.summary = "blame: " + std::to_string(blame.size()) + " definitions";
    a.exit = blame.empty() ? Exit::verdict_false : Exit::ok;
    if (blame.empty()) {
        a.next.push_back("git blame --line-porcelain <file> | ulsp ingest-blame");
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
        text += std::to_string(r.total) + " total, " + std::to_string(r.self) + " self  " +
                r.name + " (" + r.path + ") " + r.handle + "\n";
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
