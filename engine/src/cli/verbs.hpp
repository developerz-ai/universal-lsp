// The verb handlers: each turns a Session into an Answer. Index lifecycle
// verbs live in verbs_index.cpp, questions in verbs_query.cpp, doctor in
// verbs_doctor.cpp, MCP parity (explore, map, sg, trace, changes) in
// verbs_mcp.cpp, `sg --rewrite` / `--rules` in verbs_sg.cpp.
#ifndef ULSP_ENGINE_CLI_VERBS_HPP
#define ULSP_ENGINE_CLI_VERBS_HPP

#include "cli/session.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/mcp/code_tools.hpp"

#include <chrono>

namespace ulsp::cli {

Answer verb_init(Session& s);
Answer verb_sync(Session& s);
Answer verb_index(Session& s);
Answer verb_settle(Session& s);
Answer verb_status(Session& s);
Answer verb_doctor(Session& s);

Answer verb_search(Session& s);
Answer verb_symbol(Session& s);
Answer verb_relations(Session& s);
Answer verb_impact(Session& s);
Answer verb_path(Session& s);
/// `path --k`: the MCP `path` answer (verbs_mcp.cpp).
Answer path_alternatives(Session& s);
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

/// `ulsp cache ls|prune` (verbs_cache.cpp): `args` start at the subcommand;
/// `ttl` is ULSP_CACHE_TTL's. Throws UsageError on bad usage.
Exit run_cache(std::span<const std::string_view> args, const CliEnv& env, std::chrono::seconds ttl);

/// The CLI's automatic sweep, at most once a day across processes; warnings
/// and failures go to stderr and never change the command's exit code.
void sweep_when_due(const CliEnv& env, std::chrono::seconds ttl);

/// `ulsp hook pre-tool-use` (verbs_hook.cpp): outside the verb table because
/// it must never exit 2, not even on a usage error.
Exit run_hook(std::span<const std::string_view> args, const CliEnv& env);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_VERBS_HPP
