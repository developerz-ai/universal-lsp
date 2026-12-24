// The index's own commands, and moving data in and out of it.
#include "cli/command_rows.hpp"

namespace ulsp::cli::rows {
namespace {

constexpr std::string_view index_group = "Index";
constexpr std::string_view data_group = "Data in and out";

Flag no_marker_flag() {
    return {.name = "--no-marker", .help = "do not write <root>/.ulsp/index.json"};
}

Flag base_flag() {
    return {.name = "--base",
            .help = "start from this index: a snapshot, or another checkout's cache directory",
            .type = Value::path,
            .value = "<dir>"};
}

constexpr std::string_view superseded =
    "incomplete: files changed while they were indexed; `ulsp sync` takes them in";

} // namespace

std::vector<Command> index_commands() {
    return {
        {.verb = "init",
         .group = index_group,
         .summary = "build the index, or repair a broken one",
         .details = "Writes <root>/.ulsp/index.json, the marker that says the index is usable.\n"
                    "An agent's MCP server needs no init: it indexes on the first call.",
         .operands = {workspace_operand()},
         .flags = in_workspace({no_marker_flag(), base_flag()}),
         .verdict = superseded,
         .examples = {"ulsp init", "ulsp init ~/src/app --no-marker"}},
        {.verb = "sync",
         .group = index_group,
         .summary = "take in what changed since the last sync; prints `changed N files`",
         .operands = {workspace_operand()},
         .flags = in_workspace({no_marker_flag(), base_flag()}),
         .verdict = superseded,
         .examples = {"ulsp sync"}},
        {.verb = "settle",
         .group = index_group,
         .summary = "take in what changed, as `sync` does, without writing the marker",
         .operands = {workspace_operand()},
         .flags = in_workspace({}),
         .verdict = superseded,
         .tool = "settle",
         .examples = {"ulsp settle --json"}},
        {.verb = "index",
         .group = index_group,
         .summary = "rebuild the whole index from source",
         .operands = {workspace_operand()},
         .flags = in_workspace({{.name = "--rebuild",
                                 .help = "say so: a full rebuild is never implied",
                                 .required = true},
                                no_marker_flag()}),
         .verdict = superseded,
         .examples = {"ulsp index --rebuild"}},
        {.verb = "index",
         .sub = "snapshot",
         .group = index_group,
         .summary = "copy the index, consistent under a live writer, into <dir>",
         .operands = {{.name = "dir",
                       .help = "a directory that does not exist yet",
                       .required = true}},
         .flags = in_workspace({}),
         .examples = {"ulsp index snapshot /tmp/before"}},
        {.verb = "status",
         .group = index_group,
         .summary = "is the index usable and fresh, and what does it hold",
         .operands = {workspace_operand()},
         .flags = in_workspace(
             {{.name = "--strict", .help = "exit 1 unless the index is complete and fresh (CI)"}}),
         .verdict = "--strict: files changed since the last sync, or no complete marker",
         .examples = {"ulsp status", "ulsp status --strict"}},
        {.verb = "export",
         .group = data_group,
         .summary = "write the graph for other tools",
         .operands = {{.name = "file", .help = "a new file, or - for stdout", .required = true}},
         .flags = in_workspace(
             {{.name = "--jsonl",
               .help = "one JSON object for each node, then for each edge",
               .group = "format"},
              {.name = "--graphml",
               .help = "GraphML 1.0 (yEd, Gephi, NetworkX)",
               .group = "format"},
              {.name = "--scip", .help = "a SCIP index (Sourcegraph)", .group = "format"},
              {.name = "--sqlite",
               .help = "a SQLite database for ad-hoc SQL; never read back, never to stdout",
               .group = "format"}}),
         .examples = {"ulsp export --jsonl graph.jsonl", "ulsp export --scip index.scip"}},
        {.verb = "import",
         .group = data_group,
         .summary = "measure the graph against a compiler's index: proven, guessed, missing",
         .flags = in_workspace({{.name = "--scip",
                                 .help = "the SCIP index, or - for stdin",
                                 .type = Value::path,
                                 .value = "<file>",
                                 .required = true}}),
         .examples = {"ulsp import --scip index.scip"}},
        {.verb = "ingest-cochange",
         .group = data_group,
         .summary = "store which files change together, from `git log` text",
         .details = "ulsp runs no git (it starts no process): pipe the text in.",
         .operands = {{.name = "file", .help = "the log; stdin without it, or for -"}},
         .flags = in_workspace({}),
         .verdict = "no commit in the text",
         .examples =
             {"git log --format=tformat:%x00%H --name-only --no-color --no-decorate -n 2000 "
              "| ulsp ingest-cochange"}},
        {.verb = "ingest-blame",
         .group = data_group,
         .summary = "store who last changed each definition of a file, from `git blame` text",
         .operands = {{.name = "source", .help = "the file that was blamed", .required = true},
                      {.name = "file", .help = "the blame; stdin without it, or for -"}},
         .flags = in_workspace({}),
         .verdict = "the source is not indexed, or no definition was blamed",
         .examples = {"git blame --line-porcelain src/a.ts | ulsp ingest-blame src/a.ts"}},
        {.verb = "ingest-profile",
         .group = data_group,
         .summary = "store samples per definition, from a folded-stack profile (`a;b;c 42`)",
         .operands = {{.name = "file", .help = "the profile; stdin without it, or for -"}},
         .flags = in_workspace({}),
         .verdict = "no sample names a definition here",
         .examples = {"ulsp ingest-profile out.folded"}},
    };
}

} // namespace ulsp::cli::rows
