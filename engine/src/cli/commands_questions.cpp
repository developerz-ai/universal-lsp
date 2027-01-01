// The commands that answer a question about the code.
#include "cli/command_rows.hpp"

namespace ulsp::cli::rows {
namespace {

constexpr std::string_view group = "Questions";

constexpr std::string_view spec_help =
    "a #handle or a name: b, A.b (A::b, A#b), module.A; path:A.b for one in a file";

Operand symbol_operand() {
    return {.name = "symbol", .help = spec_help, .required = true};
}

Flag diff_flag() {
    return {.name = "--diff",
            .help = "the change: `git diff` output in a file, or - for stdin",
            .type = Value::path,
            .value = "<file>"};
}

Flag depth_flag(std::string_view fallback) {
    return {.name = "--depth",
            .help = "dependents at most this many hops away; tests have no limit",
            .type = Value::count,
            .value = "<n>",
            .fallback = fallback,
            .max = 100};
}

/// Reading history means running git, and ulsp starts no process (ADR 0003): the
/// refusal says how to pipe the range in.
Flag git_range_flag(std::string_view instead) {
    return {.name = "--git-range", .help = {}, .type = Value::text, .refused = instead};
}

Flag budget_flag() {
    return {.name = "--budget",
            .help = "cap the answer at this many characters (default: by the repository's size)",
            .type = Value::count,
            .value = "<chars>",
            .min = 2000,
            .max = 24000};
}

} // namespace

std::vector<Command> question_commands() {
    return {
        {.verb = "explore",
         .group = group,
         .summary = "one answer for a question or some names: blast radius, relations, source",
         .operands = {{.name = "query",
                       .help = "words, symbol names, paths or #handles",
                       .required = true,
                       .many = true}},
         .flags = in_workspace({{.name = "--max-files",
                                 .help = "files shown with source (default: by the repository's "
                                         "size)",
                                 .type = Value::count,
                                 .value = "<n>",
                                 .max = 20},
                                budget_flag()}),
         .verdict = "nothing matches",
         .tool = "explore",
         .examples = {"ulsp explore parseConfig", "ulsp explore how is the config loaded"}},
        {.verb = "search",
         .group = group,
         .summary = "find symbols by name, qualified name or words, best first",
         .operands = {{.name = "query", .help = "names or words", .required = true, .many = true}},
         .flags = in_workspace({limit_flag("20", "at most this many matches")}),
         .tool = "search",
         .examples = {"ulsp search parseConfig --limit 5"}},
        {.verb = "symbol",
         .group = group,
         .summary = "where a symbol is and what it looks like, every overload",
         .operands = {symbol_operand()},
         .flags = in_workspace({limit_flag("20", "at most this many overloads")}),
         .verdict = "no such symbol",
         .tool = "symbol",
         .examples = {"ulsp symbol src/config.ts:parseConfig"}},
        {.verb = "relations",
         .group = group,
         .summary = "what one symbol uses and what uses it, one hop each way",
         .operands = {symbol_operand()},
         .flags = in_workspace(
             {limit_flag("50", "at most this many edges each way; the totals are always said"),
              heuristic_flag()}),
         .verdict = "no such symbol",
         .tool = "relations",
         .examples = {"ulsp relations parseConfig", "ulsp relations '#ca17fc' --limit 500"}},
        {.verb = "impact",
         .group = group,
         .summary = "everything that depends on a change, transitively, and the tests in it",
         .details = "The change is the symbols named, a diff, or both.",
         .operands = {{.name = "symbol", .help = spec_help, .many = true}},
         .flags = in_workspace(
             {diff_flag(), depth_flag("3"),
              limit_flag("200", "at most this many dependents; the total is always said"),
              heuristic_flag(),
              git_range_flag("it would run git, and ulsp starts no process: pipe the diff, "
                             "`git diff A..B | ulsp impact --diff -`")}),
         .usage = "impact [symbol...] [--diff <file>]",
         .verdict = "no such symbol, or a file of the diff is not indexed (named on stderr), or "
                    "the diff is cut short",
         .tool = "impact",
         .examples = {"ulsp impact parseConfig --depth 5", "git diff | ulsp impact --diff -"}},
        {.verb = "affected",
         .group = group,
         .summary = "the test files to run for a change, one per line (CI test selection)",
         .details =
             "The list is safe to run as it is, those that proven edges tie to the change first. A "
             "test that\n"
             "only may depend on it is on it too; where nothing bounds what the change can break "
             "(a lockfile,\n"
             "a route, `main`), it is every test file, and one line on stderr says why. "
             "`[affected] outside` in\n"
             "ulsp.toml bounds a route and a `main`.",
         .operands = {{.name = "file", .help = "a changed file", .many = true}},
         .flags = in_workspace(
             {{.name = "--stdin",
               .help = "read changed files, one per line, relative to the repository's root"},
              diff_flag(),
              {.name = "--sure",
               .help = "only the tests that proven edges tie to the change, the nearest first; "
                       "others may break"},
              {.name = "--depth",
               .help = "at most this many hops away (default: all of them)",
               .type = Value::count,
               .value = "<n>",
               .max = 100},
              limit_flag("10000", "at most this many test files; the total is always said"),
              git_range_flag("it would run git, and ulsp starts no process: "
                             "pipe the diff, `git diff A..B | ulsp affected "
                             "--diff -`")}),
         .verdict = "a test may be missing from the list, stderr says which: files changed since "
                    "the last sync, a cut by --limit or --depth, a changed test that is not "
                    "indexed, a path that cannot be read, a diff that is cut short",
         .examples = {"git diff main... | ulsp affected --diff -",
                      "git diff --name-only main... | ulsp affected --stdin",
                      "git diff | ulsp affected --diff - --sure"}},
        {.verb = "path",
         .group = group,
         .summary = "how one symbol reaches another: the shortest dependency path",
         .operands = {{.name = "from", .help = spec_help, .required = true},
                      {.name = "to", .help = spec_help, .required = true}},
         .flags = in_workspace(
             {{.name = "--k",
               .help = "this many different routes, best first",
               .type = Value::count,
               .value = "<n>",
               .fallback = "1",
               .max = 5},
              {.name = "--max-hops",
               .help = "no route longer than this (default: any length for one route, 6 for more)",
               .type = Value::count,
               .value = "<n>",
               .max = 12},
              heuristic_flag()}),
         .verdict = "no path, or no such symbol",
         .tool = "path",
         .examples = {"ulsp path src/main.ts:main defaults",
                      "ulsp path src/main.ts:main defaults --k 3"}},
        {.verb = "map",
         .group = group,
         .summary = "the repository at a glance",
         .operands = {{.name = "focus", .help = "paths or #handles to rank around", .many = true}},
         .flags = in_workspace(
             {{.name = "--mode",
               .help = "the most central symbols, how the files depend on each other, the files, "
                       "or definitions nothing refers to",
               .type = Value::text,
               .value = "<mode>",
               .fallback = "repo_map",
               .choices = {"repo_map", "architecture", "file_tree", "unreferenced"}},
              budget_flag()}),
         .tool = "map",
         .examples = {"ulsp map", "ulsp map src/ --mode file_tree"}},
        {.verb = "trace",
         .group = group,
         .summary = "a stack trace to the definitions it passed through, and their callers",
         .operands = {{.name = "file", .help = "the trace; stdin without it, or for -"}},
         .flags = in_workspace({}),
         .verdict = "no frame is in this repository",
         .tool = "trace_to_symbols",
         .examples = {"ulsp trace crash.txt"}},
        {.verb = "changes",
         .group = group,
         .summary = "definitions added, removed, moved, renamed or edited since a snapshot",
         .flags = in_workspace({{.name = "--since",
                                 .help = "a directory `ulsp index snapshot` made",
                                 .type = Value::path,
                                 .value = "<dir>",
                                 .required = true}}),
         .tool = "changes_since",
         .examples = {"ulsp changes --since /tmp/before"}},
    };
}

} // namespace ulsp::cli::rows
