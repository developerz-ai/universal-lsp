# The `ulsp` command line

One binary, one table of commands. The table (`engine/src/cli/commands_*.cpp`) gives the parser,
`ulsp --help`, `ulsp <command> --help`, the messages of a wrong command line, the shell
completions and the [reference](#reference) below, so a flag is in all of them or in none.

The batch commands run the engine in this process and exit
([ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)); they never use
the daemon. Commands, flags, defaults and exit codes are stable
(`stability.md`); `tests/engine/contract/` pins them.

## Conventions

- `--flag value` and `--flag=value` are the same. `--` ends the flags: `ulsp search -- --json`
  looks for `--json`. `-` as a file is stdin or stdout.
- Every command that is about a repository takes `--root <dir>` (default:
  [the one the current directory is in](#which-repository)) and `--json`. `init`, `sync`,
  `settle`, `index`, `status`, `doctor`, `cycles`, `check-layers`, `check-docs` and `bench` take
  the repository as `[path]` too; giving it both ways is refused.
- `--json` prints one line, `{status, summary, data, next}`: [cli-json.md](cli-json.md) has each
  command's `data`. Plain text is for people and may change, but for `--version` (`X.Y.Z` and
  nothing else), `sync` (`changed N files`) and `affected` (one path per line).
- A time takes its unit (`7d`, `12h`), as in [config.md](config.md).
- On a terminal, `init`, `sync`, `settle` and `index --rebuild` show on stderr how many of the
  files they know are read. Not under `--json`, nor in a pipe.
- A wrong command line is exit 2 and two lines: what is wrong with the nearest right word, and the
  usage. `ulsp <command> --help` and `-h` are exit 0. A word other tools have for a command
  (`callers`, `refs`, `find`, `version`) is refused too, with the command that does it, your
  arguments in it.
- In a checkout that cannot be written to, `init` and `sync` index as anywhere, write no marker and
  say so on stderr; the exit code is the index's. A cache that cannot be written to ends `init`,
  `sync` and `serve` at once, with the directory and the fix; `doctor` has it as a failed row.
- Where no file is in a programming language ulsp reads, `init` and `doctor` say so, with the three
  commonest kinds of file they saw.
- `source <(ulsp completions bash)`; `zsh` and `fish` too. The deb and the rpm install them.

## Which repository

`--root <dir>` and `[path]` name the directory itself. Without them it is the one the current
directory is in, the same for every command, for `ulsp plugin` (it keeps `ulsp.lock` there) and
for a client of `ulsp serve`:

1. the nearest directory, itself first, with an index marker (`.ulsp/index.json`);
2. else the top of the git repository, a worktree's or a submodule's own;
3. else the current directory.

The search never goes above the top of the repository, nor into a directory another user owns.
When the answer is not the current directory, a `note:` on stderr names it, and paths in answers
are relative to it; `--json` has it in `data.index.root`. A file or directory you name is still
relative to where you are (`affected`, `sg`, `map`), also with `--root`. What a pipe names,
`affected --stdin` and `--diff`, is relative to the root.

**A home directory is no repository.** Nor is the root of the filesystem, `/usr`, `/home`, `/tmp`
or their like, on Windows a drive's root or `C:\Users`: no command, tool call or editor's folder
indexes one, by name or by standing in it, because that reads every file below. The answer says so
(exit 2) and what to do. Every directory below them is taken: `/app`, `/usr/src/app`, `~/project`.
One that is a project after all says so with something in it: a git repository (dotfiles kept in
`~`), an index marker, or an `ulsp.toml`, for which an empty file is enough. In a container whose
code is in `/`, or whose `HOME` is the project's directory, add that file to the image; for `/`,
name the code in it: `index.include = ["src/"]` ([config.md](config.md)).

So `ulsp init` in `services/api` indexes the whole repository. For an index of that part alone:
`ulsp init .` there, or `ulsp init services/api`. It then answers whoever stands inside it.

## Naming a symbol

What the MCP tools take ([mcp.md](mcp.md#naming-a-symbol)): a handle (`#a1b2c3`,
[ADR 0009](../architecture/decisions/0009-symbol-key-and-wire-identity.md)), a name, a qualified
name or the end of one (`Repo.find`, `A::b`, `A#b`; Elixir's `Path.join/2`), one led by its module or package
(`store.New`), each also as `path:name`. Lookups never guess: an unknown name is exit 1, with the
names that are a slip or two away and, in `next`, the same question about each. Of a name that
several symbols have, `symbol`, `relations` and `path` take the only one that is outside tests and
data files, and name the others first
([when they do not](mcp.md#naming-a-symbol)). Else it is exit 2, with the handle of each, how often it
is used and, in `next`, the same question about each. `impact` starts from them all and says so. The overloads of a name in one file, a declaration and its definition, and a type
and its constructor are one symbol: `path` takes a route between any of them, `relations` is about
the first and names the others. A class, a module or a namespace that several files of one package
open is one as well, and every answer is about all of its places, which it lists
([what is one](mcp.md#naming-a-symbol)).

`--diff` reads `git diff` output from a file or stdin. ulsp runs no git
([ADR 0003](../architecture/decisions/0003-no-external-language-servers.md)):
`git diff A..B | ulsp affected --diff -`.

## Test selection in CI

The 4 MiB index limit still applies. A test above it is in no index, and its text is searched for the
names of what the change reaches: one that has a name is in the selection, but never in `--sure` on that
evidence, and one that has none is no doubt. What is not known stays named, on stderr and in JSON
`test_files_over_limit`, and exits 1: where every test may break, where the file is over 64 MiB or could not
be read, and where the time ended first. `impact` names them too, and one that only writes the name of what
depends on the change; its exit code says nothing of them.
CI should fall back to its full test command rather than treat that partial list as exhaustive.
An empty `--sure` list does not mean it is safe to skip tests when coverage is incomplete.
A candidate needs a test path, or test evidence in its first 8 KiB. A file in a language that no plugin
reads is data, and none, once its beginning was read: 64 files, two seconds of parsing and two of
searching are the most an answer spends on them, and a candidate past that is named as well. Inline tests
beyond the first 8 KiB cannot be discovered. Non-test sources that mention a reached name remain in `too_large`, not
`test_files_over_limit`.

```bash
git diff origin/main... > change.diff
tests=$(ulsp affected --diff change.diff)
[ -z "$tests" ] || pytest $tests
```

After `ulsp init`, in a shell that stops at a failure (`bash -e`, as CI runs one). The diff goes
through a file for that: of a failed `git diff` in a pipe only "nothing changed" is left.

**What is printed is a list that is safe to run.** Where the code bounds what the change can
break, it is those tests, and nothing here says that another can reach the change; one that only may
is listed. A way to a test that no code says is missed: of 300 functions of django two lacked a test
that a template leads to ([evals.md](evals.md#which-tests-run-it-held-to-what-ran-2026-12-28)).
Where nothing bounds it, it is every test file, with one line on stderr that says why. Nothing
printed, on stderr either, and exit 0: no test here can break.

**The tests that proven edges tie to the change come first**, the nearest before those further
away; then the others, by path. `--sure` prints the first part alone (`sure` in `--json`). Those are
few, and right to run while you work; a test may break that is not among them, so no pipeline should
run them alone. Where the list is every test file, the line on stderr has both numbers.

A model of Rails is not tied to all that names another one for `has_many :lines`: the methods of
`Order` that call `lines` use a line, and `Order.find(id)` does not. A test that writes
`order.lines` may, and nothing says what `order` is. So `--sure` leaves out the tests that only name
such a class, and says so: a line on stderr, and `by_association` in `--json`, name the classes.

In a Rails application `--sure` is the short list, and the only one: the whole list is every test
file for most changes, with `outside` too
([why](../analysis/known-limits.md#affected)). A test that makes its records by a factory,
`create(:line)`, is tied to the class that `factory :line` makes, and to those that the factory makes
with it.

One kind of test no code ties to a change: one that reads a document. When a Markdown file is among
what changed, a line on stderr says that such a test was not looked for (`documents` in `--json`).

From the change, and from everything that depends on it, `affected` follows
(`engine/include/engine/index/affected.hpp`)

- every edge, a guessed one too;
- every place that spells the name and that no edge explains ([mcp.md](mcp.md#what-a-zero-says));
- from a method to who has its class: `retry_with(SyncJob)` may run its `perform`, and a
  `Port` runs the `step` of what implements it, without writing the name;
- from what nothing proven uses to who loads its file;
- from a C or C++ function to one of its name that may be it, where the syntax does not say what
  they take (`int size();` in a header);
- the test file called after a file.

What a test file defines leads to other tests alone, and the method of a class in it to whoever names
that class: a `run` of its own is no `x.run` of the program.

Two things that are started without an edge are followed too:

- what a test framework loads, to the tests that get it, by the plugin of the language
  ([`tests.given`](../plugins/authoring.md#agent-facts-tests-entry-points-string-literals)): a
  `conftest.py` to those in its directory and below, RSpec's `spec/support/` to those of that `spec/`.
  A pytest fixture goes to the tests that take it, and to all of those where none is seen to;
- a program that nothing starts without its name (`tools/show.py` with a `#!` line or a `__main__`,
  one in `examples/`, a sample beside the tests), to the code that writes that name or goes through
  its directory. One that a build, a container or a package's list of programs names stays a reason
  for every test file: nobody can say who starts it then.

**A file is listed when its language's plugin calls it a test**: there is a test in it (Rust's
`mod tests`, `it "adds" do`), or its path is one that a runner is given (`*_test.go`, `test_x.py`,
`x.test.ts`). A helper, a fixture and a `run.sh` beside them are not; a line on stderr, and `unlisted` of
`--json`, name a program beside the tests that is left out, for it may be how some of them are run.
What a framework loads for the tests (`conftest.py`, `spec/support/`, factories) is no such program.
In a language whose plugin does not say which files are tests (C, Objective-C), every file of code
with the path of a test is (`tests/`, `spec/`). `no_test_rule` of `--json` names the languages that
have files here and no rule for what a test in one looks like.

It is listed, and `all` of `--json` is true, when

| Why                                                                                                                              | `--json`                       |
| -------------------------------------------------------------------------------------------------------------------------------- | ------------------------------ |
| a changed path is not in the index: deleted, excluded, a lockfile, a build file (`package.json`), of a language without a plugin | `not_indexed`                  |
| the diff is cut short (below): what else changed is not known                                                                    | `cut`                          |
| what the diff takes out of a file was not looked for: the file took too long to read                                             | `gone_unread`                  |
| who still writes the names that the diff takes away was not asked of every file in time                                          | `gone_cut`                     |
| nothing indexed uses a changed file: a configuration, a template                                                                 | `doubts[].why`: `unused_file`  |
| the change reaches what is started from outside the code: a route, `main`, a class nothing names                                 | `doubts[].why`: `entry_point`  |
| it reaches what helps the tests, no test names it, and no plugin says which tests get it                                         | `doubts[].why`: `test_support` |
| over 200 places spell a name and may mean it, or a file took too long to read                                                    | `doubts[].why`: `unread_uses`  |

The line on stderr has the first of these that holds, in this order, and how many others were met by
then: the search ends with the first place where the program starts. A place that proven edges lead
to comes before one of a guess: `x.empty?` may be the `empty?` of any class, and the line then says
"may reach" and names what was guessed. `--json` stops at the same place, with the reasons found by
then.

A list that is not every test file and is over half of them, 20 or more, says so too: `ulsp: 33 of all
40 test files are selected; --sure lists the 2 of 33 that proven edges tie to the change`.

**Exit 1 says that the list may miss a test all the same**, and stderr which:

| Why                                                                                                          | `--json`                |
| ------------------------------------------------------------------------------------------------------------ | ----------------------- |
| files changed on disk since the last `ulsp sync`: one may be a test                                          | `index.pending_files`   |
| `--limit` cut the list; `--depth` stopped the walk                                                           | `truncated`, `deeper`   |
| a changed file that may be a test is not in the index: no plugin reads its language, it is excluded          | `tests_not_indexed`     |
| a file over the size limit, so in no index, has a name the change reaches or, with `all`, a test's path      | `too_large`             |
| a test over the size limit that names nothing the change reaches, with `all`, or was not read to its end     | `test_files_over_limit` |
| the diff is cut in a hunk, or in a head, of a hunk or a file (`\| head`, an output limit): lines are missing | `cut`                   |
| it should be every test file, and the index knows none                                                       | `all`, `total` 0        |

### Which tests start the program

A program reaches its `main` or a route from most of its code, so for one the list is often every
test file. No code says which tests start it, and you do:

```toml
[affected]
outside = ["tests/e2e/", "tests/api/test_*.py"]
```

A change that reaches a route, a `main` or a class that a framework finds by its name then has those
tests on its list, beside the ones that reach it in the code, and `all` is false. The places stay in
`doubts`. `outside = []` says that no test starts the program. An entry that covers no test file is
a configuration error (exit 3): a typo there would take tests off every list.

It does not bound what every test runs with: a changed `CMakeLists.txt`, `Rakefile` or `build.rs`, a
file of settings, a `vite.config.ts` that loads the change.

Nor does it bound a file that code loads by its name, a template, an initializer, a `.rake` file:
the test of what loads it would be missed. A commit in a large application often reaches one, or
changes a file that is not indexed (a lockfile), and its list is every test file with the key too.
`--sure` is the short list then.

The lines of a diff are looked for in the text that was indexed, whichever side of the diff that is:
after `ulsp sync`, before it, or for a patch that is not applied. Of a file that does not have them
every definition is taken as changed, and a line says so, of `affected` on stderr. The exit code stays,
for the answer is about more than what changed and lacks nothing.

A definition that the diff renames or deletes is in no index of the text after it, and who still
calls it breaks for sure. So the text before the diff is put together again, and the name of what is
gone from it looked for: a test that writes it is on the list, though not on the one of `--sure`, and
`impact` says where (`gone: function Delta (till/till.go:7 before the diff), still written at
till/delta_test.go:5`). A place that is proven to mean another definition of the name is none, nor is
one whose import, package or type cannot be those of what is gone. The same holds of a file that the
diff moves, for who imports it from where it was: the line says where it is now, and who has it by its
package, or by no import at all, is not among them.

`impact --diff` has exit 1 for a path that is not indexed, and for a diff that is cut short. One that
is cut between two hunks, or two files, reads like a whole one: nothing in it says how many there
were. Input that is no diff is exit 2. No
change at all is exit 0 with nothing printed.

`--diff` and `--stdin` read a path from the root of the index, wherever you run them: so does git
write it, in a diff and with `--name-only`. Absolute paths are taken too. `--relative` is for the
index of a part of the repository, in the directory of that index. Anywhere else a path it writes
is not indexed, or it is that of another file at the root: a line on stderr then names the file it
was read as and the one it is from here.

## A question and the files on disk

A question is about the code as it is when you ask. It reads the last checkpoint, compares it with
the disk by stat, and takes in what changed since, for its own answer: it writes nothing, so the
next one does it again until a `sync` saves it.

Of more than 256 changed files (a branch switched) it takes in those whose path or text has a word
of what you asked, 48 at most. The rest are reported: `data.index.pending_files`, a `note:` line in
text, at the end of `summary` with `--json`, on stderr where stdout is data. The commands that print
an MCP tool's answer (`explore`, `map`, `sg`, `trace`, `changes`) then say `status: partial`, never
`ok` or `not_found`: one of the files left out may have what was not found, or use what was. The
first command they offer next is `ulsp settle`. The exit code is that of the answer.

Whatever a script acts on is about the index as it was saved, and compares it with the disk:
`status`, `affected`, `impact --diff`, `export`, `cycles`, and the gates (`check-layers`,
`check-docs`, `sg --rules`, `sg --rewrite`), for which a changed file is exit 3. Run `ulsp sync`
before them.

What an answer offers next (`next:`, `next` in `--json`) is a command here, and a tool call over MCP.

A list a `--limit` cuts says out of how many, in text and as `total` and `truncated`.

Certain edges answer by default. An edge that is only a guess is counted, listed as `uncertain`
where nothing certain is, and followed with
`--allow-heuristic` ([ADR 0010](../architecture/decisions/0010-uncertain-resolution-candidate-edges.md)).
Under them `relations`, `symbol` and `impact` print an `unexplained:` line for a symbol no proven
call (for `impact`, dependency) reaches: a zero is checked against the text
([ADR 0028](../architecture/decisions/0028-a-zero-is-checked-against-the-text.md)). For one that has
proven callers, `relations` and `symbol` print it when the code has more than those; `impact` looks for
those in tests alone, and says so. How many tests `impact` found is never a bare zero: it says which
are proven, which only may run the change, and `unknown` where it found none
([mcp.md](mcp.md#what-is-known-of-the-tests)).
That reads the files of the language for 8 s at most; past them the line says how many were not
read. `affected` reads them all, however long it takes: a test left out is a red build nobody saw.
`map --mode unreferenced` lists definitions nothing in the indexed files uses, by edge or by name,
and never says "dead": exported definitions, plugin entry points,
tests, overrides and dunders are left out, and reflection is invisible. It reads to the end,
with no deadline: a second process would begin the search again, not go on with it as an agent's
session does. On a terminal stderr shows how far it is; Ctrl-C ends it, and leaves nothing behind.

## After an update

Each version of ulsp keeps an index of its own ([cache.md](cache.md#after-an-update)), and updates
come by themselves. The first question about a repository that only an earlier version has indexed
builds the new index, as long as `ulsp init` takes, and is then answered. One line on stderr says so:

```text
ulsp: indexing /srv/repo for ulsp 1.3.0: its index is of 1.2.0, and each version keeps its own
```

Stdout and the exit code are the answer's, so a script, or a CI job that restores an older cache,
needs no change. A second command meanwhile waits for the first one's index, 2 minutes at most, then it
is exit 3 (`a running ulsp is building it`). `status` and `doctor` are about the index and build none:
`status` is exit 3 until there is one. A repository nobody has indexed is exit 3 for every question, as
ever: `ulsp init` is how its owner asks for it. No `.ulsp/` marker is written either way: that is
`init`'s and `sync`'s.

## `sg`: search, rewrite, gate

`$X` in a `--rewrite` template is what it matched. A `$$$` run is not captured, so a template may
not use one, and a match inside an earlier match waits for the next run. A file whose rewrite adds
a parse error is refused and left alone (exit 1). When any other file cannot be replaced (access
rules, a read-only directory) nothing is written and it is named; when that shows only half way,
each file that has not the new text is listed. `--dry-run` prints the same diff.

A `--rules` file is TOML: each `[rule.<id>]` has `lang`, `pattern`, and optionally `message` and
`paths`, relative to the root.

A path covers a file, or a directory and all in it. One with nothing indexed is exit 2, in a rule
too: a gate that guards nothing would always pass. A search lists up to `--limit` matches; the
size of an MCP answer does not cut it.

## Data in and out

- `export` needs a destination that does not exist. `--jsonl`: a line per node, then per edge.
  `--graphml`: the same for yEd, Gephi or NetworkX. `--scip`: a document per file, UTF-8 ranges,
  with its source, so that a comparison sees a stale position. `--sqlite`: tables `meta`, `files`,
  `nodes`, `edges`; an export only, nothing reads it back (`scripts/lint/sqlite-boundary.ts`).
- `import --scip` measures the graph against a compiler's index and changes nothing. A reference
  counts as proven only where both files' source is in the SCIP index and is the indexed one;
  matches by position alone are listed apart.
- `ingest-*` read git's and a profiler's output from a pipe
  ([ADR 0017](../architecture/decisions/0017-git-history-as-piped-text.md)). They live in
  `<cache dir>/history/*.tsv`, keyed by path or handle, and the next ingest of a kind replaces
  them; a new ulsp version starts with a copy of the last one's. `symbol` then says who changed
  a definition last and what changes with it.

## Caches

Each repository has one cache per ulsp version. What the states of `cache ls` mean and which of
them `cache prune` deletes: [cache.md](cache.md).

## The hook

`ulsp hook pre-tool-use` is the Claude Code PreToolUse hook on Grep / Glob
([packaging/agents](../../packaging/agents/README.md)): it reads the hook event on
stdin and, when the pattern's words name indexed definitions, prints them with the one
`explore` call as non-blocking `additionalContext`. It answers from the last checkpoint's
symbol table alone — the mapped VIEW columns, checksummed; never the facts, records or
graph, and no disk walk (a few ms on a 24k-file repo) — and fails open: nothing to say prints nothing; a problem (a
malformed or oversized event, an unusable index, a usage error) prints one stderr line;
both **exit 0** — Claude Code reads exit 2 from a PreToolUse hook as "block
the call", so this verb sits outside the exit-code table above.

## Examples

Replayed against `tests/engine/fixtures/polyglot` after `ulsp init` by
`engine_cli_doc_examples_test`: each `$ ulsp ...` line runs, and its stdout must be the
lines below it exactly (`# exit N`: a non-zero exit code).

```console
$ ulsp search parseConfig --limit 2
1 matches for "parseConfig"
  function   parseConfig                  src/config.ts:2  #ca17fc
$ ulsp affected pkg/store.py
tests/test_service.py
$ ulsp affected src/config.ts
test/config.test.ts
tests/test_service.py
$ ulsp cycles  # exit 1
1 import cycles
  cycle: src/log.ts src/main.ts
$ ulsp check-docs
0 stale code references in the docs
```

```console
$ ulsp sg 'parseConfig($X)' --lang typescript src/
status: ok
summary: 1 match in 1 of 3 typescript files
index: epoch 1 · pending 0 files

query: ((call_expression . function: (identifier) @_c0 . arguments: (arguments . (_) @X .) .) @__match
(#eq? @_c0 "parseConfig"))

src/main.ts
  5	  const config = parseConfig("ulsp.toml");
     in function main (src/main.ts:4) #3fd5ab
     $X = "ulsp.toml"
$ ulsp sg 'parseConfig($X)' --lang typescript --rewrite 'parseConfig($X, true)' --dry-run src/
--- a/src/main.ts
+++ b/src/main.ts
@@ -2,6 +2,6 @@
 import { log } from "./log";

 export function main(): void {
-  const config = parseConfig("ulsp.toml");
+  const config = parseConfig("ulsp.toml", true);
   log(config.path);
 }
1 replacements in 1 files (dry run: nothing written)
$ ulsp affected --git-range main..HEAD  # exit 2
```

## Reference

Generated from the command table: `bin/dev golden contract` rewrites it.

### Questions

#### `explore`

```text
usage: ulsp explore <query...> [--max-files <n>] [--budget <chars>] [--root <dir>] [--json]

one answer for a question or some names: blast radius, relations, source

  query...          words, symbol names, paths or #handles

  --max-files <n>   files shown with source (default: by the repository's size)
  --budget <chars>  cap the answer at this many characters (default: by the repository's size)
  --root <dir>      the repository (default: the one this directory is in)
  --json            print the {status, summary, data, next} envelope

exit 1: nothing matches
MCP tool: explore

examples:
  ulsp explore parseConfig
  ulsp explore how is the config loaded
```

#### `search`

```text
usage: ulsp search <query...> [--limit <n>] [--root <dir>] [--json]

find symbols by name, qualified name or words, best first

  query...      names or words

  --limit <n>   at most this many matches (default: 20)
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

MCP tool: search

examples:
  ulsp search parseConfig --limit 5
```

#### `symbol`

```text
usage: ulsp symbol <symbol> [--limit <n>] [--root <dir>] [--json]

where a symbol is and what it looks like, every overload

  symbol        a #handle or a name: b, A.b (A::b, A#b), module.A; path:A.b for one in a file

  --limit <n>   at most this many overloads (default: 20)
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: no such symbol
MCP tool: symbol

examples:
  ulsp symbol src/config.ts:parseConfig
```

#### `relations`

```text
usage: ulsp relations <symbol> [--limit <n>] [--allow-heuristic] [--root <dir>] [--json]

what one symbol uses and what uses it, one hop each way

  symbol             a #handle or a name: b, A.b (A::b, A#b), module.A; path:A.b for one in a
                     file

  --limit <n>        at most this many edges each way; the totals are always said (default: 50)
  --allow-heuristic  also follow edges that are not proven (heuristic, candidate)
  --root <dir>       the repository (default: the one this directory is in)
  --json             print the {status, summary, data, next} envelope

exit 1: no such symbol
MCP tool: relations

examples:
  ulsp relations parseConfig
  ulsp relations '#ca17fc' --limit 500
```

#### `impact`

```text
usage: ulsp impact [symbol...] [--diff <file>] [options]

everything that depends on a change, transitively, and the tests in it

The change is the symbols named, a diff, or both.

  symbol...          a #handle or a name: b, A.b (A::b, A#b), module.A; path:A.b for one in a
                     file

  --diff <file>      the change: `git diff` output in a file, or - for stdin
  --depth <n>        dependents at most this many hops away; tests have no limit (default: 3)
  --limit <n>        at most this many dependents; the total is always said (default: 200)
  --allow-heuristic  also follow edges that are not proven (heuristic, candidate)
  --root <dir>       the repository (default: the one this directory is in)
  --json             print the {status, summary, data, next} envelope

exit 1: no such symbol, or a file of the diff is not indexed (named on stderr), or the diff is cut short
MCP tool: impact

examples:
  ulsp impact parseConfig --depth 5
  git diff | ulsp impact --diff -
```

#### `affected`

```text
usage: ulsp affected [file...] [--stdin] [--diff <file>] [--sure] [--depth <n>] [--limit <n>] [--root <dir>] [--json]

the test files to run for a change, one per line (CI test selection)

The list is safe to run as it is, those that proven edges tie to the change first. A test that
only may depend on it is on it too; where nothing bounds what the change can break (a lockfile,
a route, `main`), it is every test file, and one line on stderr says why. `[affected] outside` in
ulsp.toml bounds a route and a `main`.

  file...        a changed file

  --stdin        read changed files, one per line, relative to the repository's root
  --diff <file>  the change: `git diff` output in a file, or - for stdin
  --sure         only the tests that proven edges tie to the change, the nearest first; others
                 may break
  --depth <n>    at most this many hops away (default: all of them)
  --limit <n>    at most this many test files; the total is always said (default: 10000)
  --root <dir>   the repository (default: the one this directory is in)
  --json         print the {status, summary, data, next} envelope

exit 1: a test may be missing from the list, stderr says which: files changed since the last sync, a cut by --limit or --depth, a changed test that is not indexed, a path that cannot be read, a diff that is cut short

examples:
  git diff main... | ulsp affected --diff -
  git diff --name-only main... | ulsp affected --stdin
  git diff | ulsp affected --diff - --sure
```

#### `path`

```text
usage: ulsp path <from> <to> [--k <n>] [--max-hops <n>] [--allow-heuristic] [--root <dir>] [--json]

how one symbol reaches another: the shortest dependency path

  from               a #handle or a name: b, A.b (A::b, A#b), module.A; path:A.b for one in a
                     file
  to                 a #handle or a name: b, A.b (A::b, A#b), module.A; path:A.b for one in a
                     file

  --k <n>            this many different routes, best first (default: 1)
  --max-hops <n>     no route longer than this (default: any length for one route, 6 for more)
  --allow-heuristic  also follow edges that are not proven (heuristic, candidate)
  --root <dir>       the repository (default: the one this directory is in)
  --json             print the {status, summary, data, next} envelope

exit 1: no path, or no such symbol
MCP tool: path

examples:
  ulsp path src/main.ts:main defaults
  ulsp path src/main.ts:main defaults --k 3
```

#### `map`

```text
usage: ulsp map [focus...] [--mode <mode>] [--budget <chars>] [--root <dir>] [--json]

the repository at a glance

  focus...          paths or #handles to rank around

  --mode <mode>     the most central symbols, how the files depend on each other, the files, or
                    definitions nothing refers to: repo_map, architecture, file_tree,
                    unreferenced (default: repo_map)
  --budget <chars>  cap the answer at this many characters (default: by the repository's size)
  --root <dir>      the repository (default: the one this directory is in)
  --json            print the {status, summary, data, next} envelope

MCP tool: map

examples:
  ulsp map
  ulsp map src/ --mode file_tree
```

#### `trace`

```text
usage: ulsp trace [file] [--root <dir>] [--json]

a stack trace to the definitions it passed through, and their callers

  file          the trace; stdin without it, or for -

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: no frame is in this repository
MCP tool: trace_to_symbols

examples:
  ulsp trace crash.txt
```

#### `changes`

```text
usage: ulsp changes --since <dir> [--root <dir>] [--json]

definitions added, removed, moved, renamed or edited since a snapshot

  --since <dir>  a directory `ulsp index snapshot` made
  --root <dir>   the repository (default: the one this directory is in)
  --json         print the {status, summary, data, next} envelope

MCP tool: changes_since

examples:
  ulsp changes --since /tmp/before
```

### Index

#### `init`

```text
usage: ulsp init [path] [--no-marker] [--base <dir>] [--root <dir>] [--json]

build the index, or repair a broken one

Writes <root>/.ulsp/index.json, the marker that says the index is usable.
An agent's MCP server needs no init: it indexes on the first call.

  path          the repository, as --root names it

  --no-marker   do not write <root>/.ulsp/index.json
  --base <dir>  start from this index: a snapshot, or another checkout's cache directory
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: incomplete: files changed while they were indexed; `ulsp sync` takes them in

examples:
  ulsp init
  ulsp init ~/src/app --no-marker
```

#### `sync`

```text
usage: ulsp sync [path] [--no-marker] [--base <dir>] [--root <dir>] [--json]

take in what changed since the last sync; prints `changed N files`

  path          the repository, as --root names it

  --no-marker   do not write <root>/.ulsp/index.json
  --base <dir>  start from this index: a snapshot, or another checkout's cache directory
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: incomplete: files changed while they were indexed; `ulsp sync` takes them in

examples:
  ulsp sync
```

#### `settle`

```text
usage: ulsp settle [path] [--root <dir>] [--json]

take in what changed, as `sync` does, without writing the marker

  path          the repository, as --root names it

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: incomplete: files changed while they were indexed; `ulsp sync` takes them in
MCP tool: settle

examples:
  ulsp settle --json
```

#### `index`

```text
usage: ulsp index [path] --rebuild [--no-marker] [--root <dir>] [--json]

rebuild the whole index from source

  path          the repository, as --root names it

  --rebuild     say so: a full rebuild is never implied
  --no-marker   do not write <root>/.ulsp/index.json
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: incomplete: files changed while they were indexed; `ulsp sync` takes them in

examples:
  ulsp index --rebuild

usage: ulsp index snapshot <dir> [--root <dir>] [--json]

copy the index, consistent under a live writer, into <dir>

  dir           a directory that does not exist yet

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

examples:
  ulsp index snapshot /tmp/before
```

#### `status`

```text
usage: ulsp status [path] [--strict] [--root <dir>] [--json]

is the index usable and fresh, and what does it hold

  path          the repository, as --root names it

  --strict      exit 1 unless the index is complete and fresh (CI)
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: --strict: files changed since the last sync, or no complete marker

examples:
  ulsp status
  ulsp status --strict
```

### Data in and out

#### `export`

```text
usage: ulsp export <file> --jsonl|--graphml|--scip|--sqlite [--root <dir>] [--json]

write the graph for other tools

  file          a new file, or - for stdout

  --jsonl       one JSON object for each node, then for each edge
  --graphml     GraphML 1.0 (yEd, Gephi, NetworkX)
  --scip        a SCIP index (Sourcegraph)
  --sqlite      a SQLite database for ad-hoc SQL; never read back, never to stdout
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

examples:
  ulsp export --jsonl graph.jsonl
  ulsp export --scip index.scip
```

#### `import`

```text
usage: ulsp import --scip <file> [--root <dir>] [--json]

measure the graph against a compiler's index: proven, guessed, missing

  --scip <file>  the SCIP index, or - for stdin
  --root <dir>   the repository (default: the one this directory is in)
  --json         print the {status, summary, data, next} envelope

examples:
  ulsp import --scip index.scip
```

#### `ingest-cochange`

```text
usage: ulsp ingest-cochange [file] [--root <dir>] [--json]

store which files change together, from `git log` text

ulsp runs no git (it starts no process): pipe the text in.

  file          the log; stdin without it, or for -

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: no commit in the text

examples:
  git log --format=tformat:%x00%H --name-only --no-color --no-decorate -n 2000 | ulsp ingest-cochange
```

#### `ingest-blame`

```text
usage: ulsp ingest-blame <source> [file] [--root <dir>] [--json]

store who last changed each definition of a file, from `git blame` text

  source        the file that was blamed
  file          the blame; stdin without it, or for -

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: the source is not indexed, or no definition was blamed

examples:
  git blame --line-porcelain src/a.ts | ulsp ingest-blame src/a.ts
```

#### `ingest-profile`

```text
usage: ulsp ingest-profile [file] [--root <dir>] [--json]

store samples per definition, from a folded-stack profile (`a;b;c 42`)

  file          the profile; stdin without it, or for -

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: no sample names a definition here

examples:
  ulsp ingest-profile out.folded
```

### Checks and edits

#### `sg`

```text
usage: ulsp sg <pattern> --lang <id> [path...] [--rewrite <template> [--dry-run]] | --rules <file> [options]

search code by shape ($X one node, $$$ any run), rewrite it, or lint with it

--rewrite replaces every match, atomically, and refuses a file whose rewrite
adds parse errors. --rules runs a TOML file of [rule.<id>] tables (lang,
pattern, message, paths) as a lint gate.

  pattern                 code in the target language
  path...                 only this file or directory

  --lang <id>             the language: typescript, python, go, ...
  --inside <pattern>      only matches within a match of this pattern
  --has <pattern>         only matches with a match of this pattern in them
  --not-inside <pattern>  no match within a match of this pattern
  --not-has <pattern>     no match with a match of this pattern in it
  --limit <n>             at most this many matches (default: 50)
  --rewrite <template>    replace each match with this ($X: what it matched)
  --dry-run               with --rewrite: print the diff, write nothing
  --rules <file>          a file of lint rules
  --root <dir>            the repository (default: the one this directory is in)
  --json                  print the {status, summary, data, next} envelope

exit 1: --rules: a rule matched; --rewrite: a file was refused
MCP tool: structural_search

examples:
  ulsp sg 'parseConfig($X)' --lang typescript src/
  ulsp sg 'foo($X)' --lang go --rewrite 'bar($X)' --dry-run
  ulsp sg --rules lint.toml
```

#### `cycles`

```text
usage: ulsp cycles [path] [--root <dir>] [--json]

files that import each other in a circle

  path          the repository, as --root names it

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: there are cycles

examples:
  ulsp cycles
```

#### `check-layers`

```text
usage: ulsp check-layers [path] [--root <dir>] [--json]

dependencies that break the [layers.*] rules of ulsp.toml

  path          the repository, as --root names it

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: a rule is broken

examples:
  ulsp check-layers
```

#### `check-docs`

```text
usage: ulsp check-docs [path] [--root <dir>] [--json]

code spans in Markdown, like `Store.fetch`, that name nothing

  path          the repository, as --root names it

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: a span names nothing

examples:
  ulsp check-docs
```

### When something is wrong

#### `doctor`

```text
usage: ulsp doctor [path] [--root <dir>] [--json]

what is wrong here, and the command that fixes it

  path          the repository, as --root names it

  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

exit 1: a check failed (a warning is exit 0)

examples:
  ulsp doctor
```

#### `report`

```text
usage: ulsp report [--out <file>] [--include-paths] [--root <dir>] [--json]

write a file for a bug report, and print the address of the form

It holds the build, the newest crashes, counters and the places of log lines:
no source, query, file or symbol name. Nothing is sent.

  --out <file>     the file to write (default: ulsp-report-<time>.md here)
  --include-paths  also log messages and paths, which can name your files
  --root <dir>     the repository (default: the one this directory is in)
  --json           print the {status, summary, data, next} envelope

examples:
  ulsp report
```

#### `bench`

```text
usage: ulsp bench [path] [--runs <n>] [--root <dir>] [--json]

time indexing and answers here, in a throwaway cache

  path          the repository, as --root names it

  --runs <n>    answers timed for each median (default: 5)
  --root <dir>  the repository (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

examples:
  ulsp bench --runs 9
```

#### `cache ls`

```text
usage: ulsp cache ls [--json]

every repository's cache: ulsp version, size, last use, state

  --json  print the {status, summary, data, next} envelope

examples:
  ulsp cache ls
```

#### `cache prune`

```text
usage: ulsp cache prune [--older-than <time>] [--dry-run] [--json]

delete caches unused, of another ulsp version, or whose repository is gone

  --older-than <time>  unused for this long; 0: never by age (default: 7d, or ULSP_CACHE_TTL)
  --dry-run            say what would go, delete nothing
  --json               print the {status, summary, data, next} envelope

exit 1: a cache that should go was left: in use, or unsafe to touch

examples:
  ulsp cache prune --older-than 30d --dry-run
```

#### `help`

```text
usage: ulsp help [command...] [--json]

this list, or one command's help; --json: the whole table

  command...  search, cache prune, ...

  --json      print the {status, summary, data, next} envelope

examples:
  ulsp help cache prune
  ulsp help --json
```

### Serving agents and editors

#### `serve`

```text
usage: ulsp serve --mcp|--lsp [--no-daemon]

answer an agent (MCP) or an editor (LSP) over stdin and stdout

Through the shared daemon, started on first use. With --no-daemon in this
process, which exits when stdin closes and leaves only the cache behind.
The repository is the one it is started in, unless the client names another.

  --mcp        the Model Context Protocol
  --lsp        the Language Server Protocol
  --no-daemon  serve from this process

exit 1: the session broke off: the client went away, or sent `exit` without `shutdown`

examples:
  ulsp serve --mcp
  ulsp serve --lsp --no-daemon
```

#### `daemon status`

```text
usage: ulsp daemon status [--json]

every repository the shared daemon has loaded

  --json  print the {status, summary, data, next} envelope

exit 1: no daemon runs (one starts when a client connects)
MCP tool: status

examples:
  ulsp daemon status
```

#### `daemon stats`

```text
usage: ulsp daemon stats [--json]

the daemon's threads, memory and sessions

  --json  print the {status, summary, data, next} envelope

exit 1: no daemon runs

examples:
  ulsp daemon stats
```

#### `daemon stop`

```text
usage: ulsp daemon stop [--json]

ask the daemon to finish what it is answering and exit

  --json  print the {status, summary, data, next} envelope

exit 1: no daemon runs

examples:
  ulsp daemon stop
```

#### `daemon run`

```text
usage: ulsp daemon run

be the daemon, in the foreground (what `serve` starts)

examples:
  ulsp daemon run
```

#### `service install`

```text
usage: ulsp service install [--memory-high <size>] [--dry-run] [--json]

write the user units that start the daemon on a connection

systemd on Linux, launchd on macOS. Prints the command that enables them;
ulsp never runs it.

  --memory-high <size>  the unit's memory limit (default: 4G)
  --dry-run             print the units, write nothing
  --json                print the {status, summary, data, next} envelope

examples:
  ulsp service install --memory-high 2G
```

#### `service uninstall`

```text
usage: ulsp service uninstall [--dry-run] [--json]

remove the user units

  --dry-run  say what would go, remove nothing
  --json     print the {status, summary, data, next} envelope

exit 1: the socket is still enabled: disable it first

examples:
  ulsp service uninstall
```

#### `service status`

```text
usage: ulsp service status [--json]

are the units installed and enabled, is there a socket

  --json  print the {status, summary, data, next} envelope

exit 1: the units are not installed

examples:
  ulsp service status
```

#### `hook pre-tool-use`

```text
usage: ulsp hook pre-tool-use

Claude Code's PreToolUse hook on Grep and Glob: names what the index defines

Reads the event on stdin. It never blocks a call: whatever goes wrong is one
line on stderr and exit 0.

examples:
  ulsp hook pre-tool-use
```

### Setup

#### `install`

```text
usage: ulsp install --client <name> [--hooks] | --project [--root <dir>] [options]

register the MCP server with an agent or an editor

--client edits that client's own user configuration, and adds a short block to
the instructions file of one that has it. --project adds an entry to the
repository's .mcp.json, to commit: it starts the ulsp a person has, and
fetches it with bunx or npx for one who has none. Again: updates an entry
another version of ulsp wrote.

  --client <name>  the client to set up; may be given again: claude, codex, cursor, opencode,
                   zed, vscode
  --hooks          claude: also the Grep/Glob hook in ~/.claude/settings.json
  --project        the repository instead: .mcp.json, for all who work on it
  --root <dir>     with --project: the repository (default: the one this directory is in)
  --dry-run        print the diff, write nothing
  --json           print the {status, summary, data, next} envelope

examples:
  ulsp install --client claude --hooks
  ulsp install --client codex --client zed --dry-run
  ulsp install --project
```

#### `uninstall`

```text
usage: ulsp uninstall --client <name> | --project [--root <dir>] [options]

take the MCP server out of a client again

Restores a file byte for byte when it is as `install` left it, and removes only
ulsp's own entry otherwise.

  --client <name>  the client to clean; may be given again: claude, codex, cursor, opencode,
                   zed, vscode
  --project        the repository instead: its .mcp.json
  --root <dir>     with --project: the repository (default: the one this directory is in)
  --dry-run        print the diff, write nothing
  --json           print the {status, summary, data, next} envelope

examples:
  ulsp uninstall --client claude
  ulsp uninstall --project
```

#### `plugin install`

```text
usage: ulsp plugin install [git-url[@ref]] [--root <dir>] [--json]

pin a community plugin in ulsp.lock, or fetch what ulsp.lock pins

Fetches the repository's archive over HTTPS, validates it and pins its commit
and content hash. Without a URL: fetches the pins this machine lacks.

  git-url[@ref]  a tag, branch or commit after @

  --root <dir>   the project holding ulsp.lock (default: the one this directory is in)
  --json         print the {status, summary, data, next} envelope

examples:
  ulsp plugin install https://github.com/acme/ulsp-zig@v1.2.0
```

#### `plugin update`

```text
usage: ulsp plugin update [name] [--root <dir>] [--json]

move pins to what their tag or branch names now

  name          as `ulsp plugin list` shows it

  --root <dir>  the project holding ulsp.lock (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

examples:
  ulsp plugin update
```

#### `plugin remove`

```text
usage: ulsp plugin remove <name> [--root <dir>] [--json]

take a plugin out of ulsp.lock

  name          as `ulsp plugin list` shows it

  --root <dir>  the project holding ulsp.lock (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

examples:
  ulsp plugin remove zig
```

#### `plugin list`

```text
usage: ulsp plugin list [--root <dir>] [--json]

the pinned plugins, and whether this machine has them

  --root <dir>  the project holding ulsp.lock (default: the one this directory is in)
  --json        print the {status, summary, data, next} envelope

examples:
  ulsp plugin list
```

#### `plugin check`

```text
usage: ulsp plugin check <dir> [--json]

validate a plugin's directory the way the engine loads it

  dir     the directory holding plugin.lua

  --json  print the {status, summary, data, next} envelope

exit 1: the plugin is invalid; the answer says what and how to fix it

examples:
  ulsp plugin check ./my-plugin
```

#### `update`

```text
usage: ulsp update [--check | --dry-run] [--channel <name> | --version <X.Y.Z>] | --rollback | --auto <on|off|run> | --notice <on|off> [options]

replace this binary with a newer release, verified

Downloads from GitHub, checks the signature and the sha256, and keeps the old
binary for --rollback. A ulsp that no package manager owns does this by itself:
once a day, when a session starts, to the newest release of its major version
that is a day old, and again within hours after it failed. --version holds it
at that one. Only `update`, `plugin install` and `plugin update` use the network.

  --check              say whether there is a newer release, no more
  --dry-run            download and verify, replace nothing
  --channel <name>     where to look; beta has prereleases too: stable, beta (default: stable)
  --version <X.Y.Z>    exactly that release, older ones too
  --rollback           back to the binary the last update replaced
  --auto <on|off|run>  updates by itself (on until you turn it off); run: what a session starts:
                       on, off, run
  --notice <on|off>    a line about a newer release after a command you typed, once a day (off
                       until you turn it on; for an install something else updates): on, off
  --json               print the {status, summary, data, next} envelope

examples:
  ulsp update --check
  ulsp update
  ulsp update --auto off
```

#### `completions`

```text
usage: ulsp completions <shell>

print a shell's completion script

  shell  bash, zsh or fish

examples:
  ulsp completions bash > ~/.local/share/bash-completion/completions/ulsp
```

### Exit codes

| Code | `status`   | Meaning                                                                                                                  |
| ---- | ---------- | ------------------------------------------------------------------------------------------------------------------------ |
| 0    | `ok`       | it did it, or the answer is yes                                                                                          |
| 1    | `false`    | it ran, and the answer is no: `ulsp <command> --help` says to what                                                       |
| 2    | `usage`    | the command line, a file it names, a client's config or an environment variable is wrong                                 |
| 3    | `unusable` | the repository is not ready: no index, a broken one, one behind the files on disk, or a wrong `ulsp.toml` or `ulsp.lock` |
| 4    | `error`    | it failed: a file, the network, or a bug (`ulsp report`)                                                                 |
