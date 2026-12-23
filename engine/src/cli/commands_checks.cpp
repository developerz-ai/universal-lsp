// Gates and edits (exit 1 on a finding), and what helps when something is wrong.
#include "cli/command_rows.hpp"

namespace ulsp::cli::rows {
namespace {

constexpr std::string_view check_group = "Checks and edits";
constexpr std::string_view help_group = "When something is wrong";

Flag pattern_flag(std::string_view name, std::string_view help) {
    return {.name = name, .help = help, .type = Value::text, .value = "<pattern>"};
}

} // namespace

std::vector<Command> check_commands() {
    return {
        {.verb = "sg",
         .group = check_group,
         .summary = "search code by shape ($X one node, $$$ any run), rewrite it, or lint with it",
         .details = "--rewrite replaces every match, atomically, and refuses a file whose rewrite\n"
                    "adds parse errors. --rules runs a TOML file of [rule.<id>] tables (lang,\n"
                    "pattern, message, paths) as a lint gate.",
         .operands = {{.name = "pattern", .help = "code in the target language"},
                      {.name = "path", .help = "only this file or directory", .many = true}},
         .flags = in_workspace(
             {{.name = "--lang",
               .help = "the language: typescript, python, go, ...",
               .type = Value::text,
               .value = "<id>"},
              pattern_flag("--inside", "only matches within a match of this pattern"),
              pattern_flag("--has", "only matches with a match of this pattern in them"),
              pattern_flag("--not-inside", "no match within a match of this pattern"),
              pattern_flag("--not-has", "no match with a match of this pattern in it"),
              limit_flag("50", "at most this many matches"),
              {.name = "--rewrite",
               .help = "replace each match with this ($X: what it matched)",
               .type = Value::text,
               .value = "<template>"},
              {.name = "--dry-run", .help = "with --rewrite: print the diff, write nothing"},
              {.name = "--rules",
               .help = "a file of lint rules",
               .type = Value::path,
               .value = "<file>"}}),
         .usage = "sg <pattern> --lang <id> [path...] [--rewrite <template> [--dry-run]] | "
                  "--rules <file>",
         .verdict = "--rules: a rule matched; --rewrite: a file was refused",
         .tool = "structural_search",
         .examples = {"ulsp sg 'parseConfig($X)' --lang typescript src/",
                      "ulsp sg 'foo($X)' --lang go --rewrite 'bar($X)' --dry-run",
                      "ulsp sg --rules lint.toml"}},
        {.verb = "cycles",
         .group = check_group,
         .summary = "files that import each other in a circle",
         .operands = {workspace_operand()},
         .flags = in_workspace({}),
         .verdict = "there are cycles",
         .examples = {"ulsp cycles"}},
        {.verb = "check-layers",
         .group = check_group,
         .summary = "dependencies that break the [layers.*] rules of ulsp.toml",
         .operands = {workspace_operand()},
         .flags = in_workspace({}),
         .verdict = "a rule is broken",
         .examples = {"ulsp check-layers"}},
        {.verb = "check-docs",
         .group = check_group,
         .summary = "code spans in Markdown, like `Store.fetch`, that name nothing",
         .operands = {workspace_operand()},
         .flags = in_workspace({}),
         .verdict = "a span names nothing",
         .examples = {"ulsp check-docs"}},
        {.verb = "doctor",
         .group = help_group,
         .summary = "what is wrong here, and the command that fixes it",
         .operands = {workspace_operand()},
         .flags = in_workspace({}),
         .verdict = "a check failed (a warning is exit 0)",
         .examples = {"ulsp doctor"}},
        {.verb = "report",
         .group = help_group,
         .summary = "write a file for a bug report, and print the address of the form",
         .details =
             "It holds the build, the newest crashes, counters and the places of log lines:\n"
             "no source, query, file or symbol name. Nothing is sent.",
         .flags =
             in_workspace({{.name = "--out",
                            .help = "the file to write",
                            .type = Value::path,
                            .value = "<file>",
                            .fallback = "ulsp-report-<time>.md here"},
                           {.name = "--include-paths",
                            .help = "also log messages and paths, which can name your files"}}),
         .examples = {"ulsp report"}},
        {.verb = "bench",
         .group = help_group,
         .summary = "time indexing and answers here, in a throwaway cache",
         .operands = {workspace_operand()},
         .flags = in_workspace({{.name = "--runs",
                                 .help = "answers timed for each median",
                                 .type = Value::count,
                                 .value = "<n>",
                                 .fallback = "5"}}),
         .examples = {"ulsp bench --runs 9"}},
        {.verb = "cache",
         .sub = "ls",
         .group = help_group,
         .summary = "every repository's cache: ulsp version, size, last use, state",
         .flags = {json_flag()},
         .examples = {"ulsp cache ls"}},
        {.verb = "cache",
         .sub = "prune",
         .group = help_group,
         .summary = "delete caches unused, of another ulsp version, or whose repository is gone",
         .flags = {{.name = "--older-than",
                    .help = "unused for this long; 0: never by age",
                    .type = Value::duration,
                    .value = "<time>",
                    .fallback = "7d",
                    .env = "ULSP_CACHE_TTL"},
                   {.name = "--dry-run", .help = "say what would go, delete nothing"},
                   json_flag()},
         .verdict = "a cache that should go was left: in use, or unsafe to touch",
         .examples = {"ulsp cache prune --older-than 30d --dry-run"}},
        {.verb = "help",
         .group = help_group,
         .summary = "this list, or one command's help; --json: the whole table",
         .operands = {{.name = "command", .help = "search, cache prune, ...", .many = true}},
         .flags = {json_flag()},
         .examples = {"ulsp help cache prune", "ulsp help --json"}},
    };
}

} // namespace ulsp::cli::rows
