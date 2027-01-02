// The verb handlers: each turns a Session into an Answer. Index lifecycle
// verbs live in verbs_index.cpp, questions in verbs_query.cpp and
// verbs_path.cpp, doctor in verbs_doctor.cpp, MCP parity (explore, map, sg, trace, changes) in
// verbs_mcp.cpp, `sg --rewrite` / `--rules` in verbs_sg.cpp.
#ifndef ULSP_ENGINE_CLI_VERBS_HPP
#define ULSP_ENGINE_CLI_VERBS_HPP

#include "cli/session.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/index/queries.hpp"
#include "engine/mcp/code_tools.hpp"

#include <chrono>
#include <span>
#include <string>

namespace ulsp::cli {

/// `read()`, over something the command line names: a file's content, a directory. What is
/// wrong with it is the command line's to put right (exit 2), not the repository's.
template <class F>
auto named_input(F&& read) {
    try {
        return read();
    } catch (const core::ConfigError& e) {
        throw VerbFailure(Exit::usage, e.problem(), e.fix());
    }
}

/// The exit code of `error`, which ended a command about one repository: 2 where it is about what
/// the command line names, 3 where it is about the state of the repository, a broken ulsp.toml,
/// ulsp.lock, .git file or cache.
Exit exit_of(const core::Error& error);

/// Sets data.`field` to the method answered for, as its language writes it, where `spec` says
/// the other kind and there is none (indexer::other_side).
void set_read_as(Session& s, const indexer::IndexSnapshot& snap, std::string_view spec,
                 const std::vector<indexer::Row>& rows, std::string_view field);

/// The one symbol operand `at` names, and what was passed over for it (indexer::meant_symbol).
/// None is exit 1. Several are exit 2, each listed and this command line for each in `next`:
/// an answer about one of them would be about a symbol nobody chose.
indexer::Meant one_symbol(const Session& s, const indexer::IndexSnapshot& snap, std::size_t at);

/// "no file here is in a programming language ulsp reads (seen: 41 .zig, 3 .nim)": for a
/// repository whose questions all come back empty, once the disk was walked. "" when `indexed`
/// holds code.
std::string no_code_note(const indexer::WorkspaceIndex& index,
                         std::span<const indexer::RecordPtr> indexed,
                         const analysis::parse::LanguageRegistry& languages);

Answer verb_init(Session& s);
Answer verb_sync(Session& s);
Answer verb_rebuild(Session& s);
Answer verb_snapshot(Session& s);
Answer verb_settle(Session& s);
Answer verb_status(Session& s);
Answer verb_doctor(Session& s);

Answer verb_search(Session& s);
Answer verb_symbol(Session& s);
Answer verb_relations(Session& s);
Answer verb_impact(Session& s);
/// verbs_path.cpp: one route or `--k` of them, one JSON shape.
Answer verb_path(Session& s);
Answer verb_affected(Session& s);
Answer verb_cycles(Session& s);
Answer verb_check_layers(Session& s);
Answer verb_check_docs(Session& s);

Answer verb_explore(Session& s);
Answer verb_map(Session& s);
Answer verb_sg(Session& s);
Answer verb_trace(Session& s);
Answer verb_bench(Session& s);

/// verbs_export.cpp: data out and in (F11-F14).
Answer verb_export(Session& s);
Answer verb_import(Session& s);
Answer verb_ingest_cochange(Session& s);
Answer verb_ingest_blame(Session& s);
Answer verb_ingest_profile(Session& s);
Answer verb_changes(Session& s);

/// `ulsp report` (verbs_report.cpp).
Answer verb_report(Session& s);

/// `sg --rewrite` and `sg --rules` (verbs_sg.cpp).
/// `fault` is a test seam (edit::ReplaceFault).
Answer sg_rewrite(Session& s, const mcp::StructuralParams& params, const std::string& replacement,
                  const edit::ReplaceFault& fault = {});
Answer sg_rules(Session& s, const std::string& file);

/// `ulsp cache ls|prune` (verbs_cache.cpp); `ttl` is ULSP_CACHE_TTL's.
Answer run_cache(const Parsed& parsed, const CliEnv& env, std::chrono::seconds ttl,
                 const Output& out);

/// The CLI's automatic sweep, at most once a day across processes; warnings
/// and failures go to stderr and never change the command's exit code.
void sweep_when_due(const CliEnv& env, std::chrono::seconds ttl);

/// `ulsp hook pre-tool-use` (verbs_hook.cpp), `args` starting at `hook`: apart from
/// the others because it must never exit 2, not even on a usage error.
Exit run_hook(std::span<const std::string_view> args, const CliEnv& env);

/// Whether this library runs `command`; the rest are `Outside::handlers`.
bool has_handler(const Command& command);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_VERBS_HPP
