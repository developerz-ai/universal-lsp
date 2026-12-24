// What a question about a change is given: paths as operands, `--stdin`, `--diff`.
#ifndef ULSP_ENGINE_CLI_CHANGED_INPUT_HPP
#define ULSP_ENGINE_CLI_CHANGED_INPUT_HPP

#include "cli/session.hpp"
#include "engine/index/queries.hpp"

#include <string>
#include <vector>

namespace ulsp::cli {

/// Paths as given (relative to cwd or absolute) made workspace-relative.
std::vector<std::string> workspace_paths(const Session& s, const std::vector<std::string>& in);

/// The lines of `--stdin`, workspace-relative. They are relative to the root, as
/// `git diff --name-only` writes them wherever it runs and as `--diff` reads them. One that
/// names an indexed file from the current directory was perhaps meant so (`--relative`):
/// that is said, for the tests of the wrong file look like those of the right one.
std::vector<std::string> read_paths(const Session& s, const indexer::IndexSnapshot& snap);

/// The changed lines `--diff <from>` names. No diff at all (a file list, an error
/// message piped in) is a usage error, never "nothing changed".
indexer::LineRanges read_diff(const Session& s, const std::string& from);

} // namespace ulsp::cli

#endif // ULSP_ENGINE_CLI_CHANGED_INPUT_HPP
