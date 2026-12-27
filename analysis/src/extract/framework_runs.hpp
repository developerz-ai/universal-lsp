// The calls that run a method of another name (plugin.lua `runs`): `SyncJob.perform_later(1)`
// makes a SyncJob and runs its `perform`. Each gets a second reference, of that method, at the
// place of the word that is written there (kRun).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_FRAMEWORK_RUNS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_FRAMEWORK_RUNS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/plugin/compile_rules.hpp"

#include <tree_sitter/api.h>

#include <span>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Adds them to `facts`, whose receivers have their types already. `root`: its tree; a
/// parse::ParentCache has to be open.
void add_framework_runs(FileFacts& facts, std::span<const plugin::RunRule> rules, TSNode root,
                        std::string_view source);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_FRAMEWORK_RUNS_HPP
