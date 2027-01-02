# What `--json` answers

Every command that takes `--json` prints one line, and nothing else, on stdout:

```json
{"status": "ok", "summary": "changed 1 files", "data": {...}, "next": ["ulsp sync /repo"]}
```

| Key       | Type            | Meaning                                                                                                                                      |
| --------- | --------------- | -------------------------------------------------------------------------------------------------------------------------------------------- |
| `status`  | string          | the exit code, spelled: `ok` 0, `false` 1, `usage` 2, `unusable` 3, `error` 4                                                                |
| `summary` | string          | one line for a person; its wording may change. Ends in what the index lacks: files changed since the last sync, paths that could not be read |
| `data`    | object          | the tables below                                                                                                                             |
| `next`    | array of string | commands worth running now, as they are: every value filled in and quoted for a POSIX shell                                                  |

This is the contract for scripts (`stability.md`). A field keeps its name, type
and meaning until the next major version; new ones appear in any release, so ignore a field you
do not know. Plain text output is for people and may change.

With `usage`, `unusable` or `error` the command stopped early: `data` may lack any field. So it
does with `false` when `relations`, `impact` or `path` was given a name no symbol has (`nearest` is
there), and when `plugin check` was given an invalid plugin.

Paths in the graph (`path`, `files`) are relative to the repository, with `/` on every platform.
Lines start at 1. Sizes are bytes. A type ending in `?` marks a field that may be left out, and
`<id>` stands for any key.

Tables, and not JSON Schema files: whoever writes a script needs the meaning beside the type, and
a second file for it would drift. They are as strict as a schema. `engine_contract_cli_json_test`
runs every command and fails on a field without a row, a row without a field, or another type.

## Shapes

### symbol

| Field         | Type     | Meaning                                                                                                     |
| ------------- | -------- | ----------------------------------------------------------------------------------------------------------- |
| `path`        | string   | the file                                                                                                    |
| `kind`        | string   | `function`, `class`, ...: [the list](../plugins/kinds.md); or `file`                                        |
| `name`        | string?  | qualified: `Store.fetch`; none on a file, nor the next three                                                |
| `line`        | integer? | where its definition starts                                                                                 |
| `end_line`    | integer? | where it ends                                                                                               |
| `handle`      | string?  | `#a1b2c3`: names this symbol in any command or MCP call                                                     |
| `place_count` | integer? | in `candidates[]` and `passed_over[]`: how many places a container has that several files open; this is one |

### related

| Field               | Type     | Meaning                                                                                              |
| ------------------- | -------- | ---------------------------------------------------------------------------------------------------- |
| `path`, `kind`      | string   | as in [symbol](#symbol)                                                                              |
| `name`, `handle`    | string?  | as in [symbol](#symbol)                                                                              |
| `line`, `end_line`  | integer? | as in [symbol](#symbol)                                                                              |
| `edge`              | string   | `calls`, `references`, `imports`, `type_of` (a Rails model of one it `belongs_to`), ...              |
| `provenance`        | string   | how it was found: `resolved`, `name_unique`, `heuristic`, `synthesized`                              |
| `candidates`        | integer  | how many symbols the name may mean; 0 when it means this one                                         |
| `proven_by`         | string?  | `every_candidate`: the use can mean `candidates` definitions, and the question is about each of them |
| `use_lines`         | array?   | in `relations`, where the one uses the other, 1-based, in the file of the one that does              |
| `use_lines[]`       | integer  | a line                                                                                               |
| `uncertain_lines`   | array?   | of a proven edge: other lines of the one that does, with the name and not proven to mean the symbol  |
| `uncertain_lines[]` | integer  | a line                                                                                               |

### unexplained

What the edges leave open ([mcp.md](mcp.md#what-a-zero-says)). One per symbol of the question that
no proven edge reaches; in `symbol` and `relations` also one per other symbol whose name the code has
where no edge says why, or whose files were not all read.

| Field                                  | Type                | Meaning                                                                                                                                                          |
| -------------------------------------- | ------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `symbol`                               | [symbol](#symbol)   | the one asked about; in `impact`, one no proven dependency reaches                                                                                               |
| `uses`                                 | array               | places in the code that spell its name and that no edge explains, a guess neither, at most 20                                                                    |
| `uses[]`                               | [use](#use)         | -                                                                                                                                                                |
| `aliases`                              | array               | imports that give it another name, at most 20                                                                                                                    |
| `aliases[]`                            | [use](#use)         | -                                                                                                                                                                |
| `elsewhere`                            | array               | uses by the name another language has for it, at most 20: Java's `UtilKt.other()` of Kotlin's `@JvmName("other") fun run()`                                      |
| `elsewhere[]`                          | [use](#use)         | -                                                                                                                                                                |
| `imports`                              | array               | import and export lines that are proven to be of it, in files that do no more with it: `export { open } from './a'`, `__all__`                                   |
| `imports[]`                            | [use](#use)         | -                                                                                                                                                                |
| `strings`                              | array               | strings that spell it: a framework may look it up by one                                                                                                         |
| `strings[]`                            | [use](#use)         | -                                                                                                                                                                |
| `through_overridden`                   | integer             | how many use a method that it overrides, by its shape too, and may run this one; those among the guesses too                                                     |
| `more`                                 | boolean             | there are more `uses` than listed                                                                                                                                |
| `complete`                             | boolean             | false: the search stopped early, so an empty `uses` says nothing                                                                                                 |
| `unread_files`                         | integer             | the files it did not read, or not to the end: 0 when `complete`                                                                                                  |
| `not_read`                             | array               | files that may use the name and that nobody read: a bundle that writes it and was not parsed, source over the size limit                                         |
| `not_read[].path`, `not_read[].reason` | string              | the file, and why it was not read                                                                                                                                |
| `guesses`                              | array               | where nothing is proven, edges to it that are only guesses, 20 for all the symbols of the answer; empty with `--allow-heuristic`, which has them among its edges |
| `guesses[]`                            | [related](#related) | -                                                                                                                                                                |
| `total_guesses`                        | integer             | how many there are                                                                                                                                               |

### use

| Field  | Type    | Meaning  |
| ------ | ------- | -------- |
| `path` | string  | the file |
| `line` | integer | the line |
| `code` | string  | its text |

### index

| Field                                                                                                                               | Type     | Meaning                                                                                                                                                |
| ----------------------------------------------------------------------------------------------------------------------------------- | -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------ |
| `root`, `cache_dir`                                                                                                                 | string   | the repository, and where its index is                                                                                                                 |
| `epoch`                                                                                                                             | integer  | counts the versions of this index                                                                                                                      |
| `reconciled`                                                                                                                        | boolean  | it was compared with the files on disk                                                                                                                 |
| `pending_files`                                                                                                                     | integer  | files that changed since and are not in the answer                                                                                                     |
| `pending`                                                                                                                           | array    | up to 20 of them                                                                                                                                       |
| `pending[]`                                                                                                                         | string   | a path                                                                                                                                                 |
| `load`                                                                                                                              | object   | how long opening it took                                                                                                                               |
| `load.open_ms`, `load.decode_ms`, `load.publish_ms`                                                                                 | integer  | in milliseconds                                                                                                                                        |
| `left_out_source`                                                                                                                   | integer  | source files git tracks that this index leaves out: a "nothing calls it" is not about them                                                             |
| `left_out`                                                                                                                          | array    | up to 20 of the directories and patterns they are in, most source files first ([config.md](config.md#what-is-left-out))                                |
| `left_out[].path`                                                                                                                   | string   | the directory, or the `.gitattributes` pattern                                                                                                         |
| `left_out[].by`                                                                                                                     | string   | `name` or `gitattributes`: what left it out                                                                                                            |
| `left_out[].tracked`, `left_out[].source`                                                                                           | integer  | files git tracks there; those in a language whose calls ulsp records                                                                                   |
| `left_out[].bring_back`                                                                                                             | string   | the `index.exclude` entry in `ulsp.toml` that indexes it                                                                                               |
| `git_index_problem`                                                                                                                 | string   | why `.git/index` was not read, so that names alone decided; empty when it was                                                                          |
| `files`, `symbols`                                                                                                                  | integer? | how many there are; not in `sync` and `settle`, which count what changed                                                                               |
| `edges`, `parse_errors`, `unparsed`, `failed`                                                                                       | integer? | edges, files with syntax errors, files skipped on purpose, files whose extraction failed; these rows and the next in `init`, `index` and `status` only |
| `languages`                                                                                                                         | object?  | the same per language id, and `config` for resolver configuration                                                                                      |
| `languages.<id>.tier`                                                                                                               | string?  | `syntax`, `structure` or `semantics` ([languages.md](../plugins/languages.md)); none for `config`                                                      |
| `languages.<id>.files`, `languages.<id>.symbols`, `languages.<id>.parse_errors`, `languages.<id>.unparsed`, `languages.<id>.failed` | integer  | as above                                                                                                                                               |
| `failures`                                                                                                                          | array?   | every file whose extraction failed; it is indexed without symbols                                                                                      |
| `failures[].path`, `failures[].reason`                                                                                              | string   | the file, and why                                                                                                                                      |
| `unparsed_files`                                                                                                                    | array?   | up to 20 of the files skipped on purpose, first those in a language that has callers                                                                   |
| `unparsed_files[].path`, `unparsed_files[].reason`                                                                                  | string   | the file, and why                                                                                                                                      |

## `init`, `index`, `sync`, `settle`

| Field              | Type            | Meaning                                                     |
| ------------------ | --------------- | ----------------------------------------------------------- |
| `index`            | [index](#index) | the index afterwards                                        |
| `changed`          | integer         | files that differed                                         |
| `parsed`, `reused` | integer         | files read again, and files another index had already       |
| `resolved`         | integer         | files looked up again: a name they ask for changed too      |
| `loaded_from`      | string          | `own`, `base` or `none`                                     |
| `discarded`        | string          | why the index there was not usable; "" when it was          |
| `checkpoint_bytes` | integer         | written to disk; 0 when nothing changed                     |
| `elapsed_ms`       | integer         | how long it took                                            |
| `complete`         | boolean         | false: files changed meanwhile, `ulsp sync` takes them in   |
| `marker`           | boolean         | `.ulsp/index.json` was written                              |
| `problems`         | array           | what was read in part or not at all, a sentence for each    |
| `resolved_anew`    | string          | why the saved resolutions were of no use; "" when they were |

## `index snapshot`

| Field      | Type    | Meaning                      |
| ---------- | ------- | ---------------------------- |
| `dir`      | string  | the copy                     |
| `epoch`    | integer | of the index copied          |
| `sequence` | integer | counts its writes to disk    |
| `linked`   | boolean | hard links, not copied bytes |

## `status`

Exit 1 with `--strict`: not `marker.complete`, or `index.pending_files` is not 0.

| Field                   | Type            | Meaning                                           |
| ----------------------- | --------------- | ------------------------------------------------- |
| `marker`                | object          | `.ulsp/index.json`, which `init` and `sync` write |
| `marker.path`           | string          | where it is                                       |
| `marker.present`        | boolean         | it is there and readable                          |
| `marker.complete`       | boolean         | the last `init` or `sync` finished                |
| `marker.engine_version` | string?         | the ulsp that wrote it                            |
| `marker.epoch`          | integer?        | the epoch it wrote                                |
| `marker.problem`        | string?         | why it is not `present`                           |
| `index`                 | [index](#index) | the index the answer is from                      |
| `crash`                 | string?         | a line about a crash since the last `status`      |

## `doctor`

| Field                | Type    | Meaning                                                          |
| -------------------- | ------- | ---------------------------------------------------------------- |
| `checks`             | array   | one item per thing that can be wrong                             |
| `checks[].check`     | string  | what: `daemon`, `cache`, `config`, `index`, `client <name>`, ... |
| `checks[].status`    | string  | `ok`, `warn` (works, worth knowing) or `fail`                    |
| `checks[].detail`    | string  | what was found                                                   |
| `checks[].fix`       | string  | what to run or change; "" when nothing                           |
| `warnings`, `failed` | integer | how many of each; `failed` above 0 is exit 1                     |

## `search`

| Field          | Type              | Meaning                                                                      |
| -------------- | ----------------- | ---------------------------------------------------------------------------- |
| `query`        | string            | the words asked for                                                          |
| `hits`         | array             | best first, at most `--limit`                                                |
| `hits[]`       | [symbol](#symbol) | -                                                                            |
| `hits[].score` | number            | larger is better; its scale may change                                       |
| `total`        | integer           | how many match                                                               |
| `truncated`    | boolean           | `--limit` cut the list                                                       |
| `nearest`      | array?            | when the name is none here: what it may have been meant to be, nearest first |
| `nearest[]`    | [symbol](#symbol) | -                                                                            |
| `index`        | [index](#index)   | the index the answer is from                                                 |

## `symbol`

| Field                                      | Type                        | Meaning                                                                                                                      |
| ------------------------------------------ | --------------------------- | ---------------------------------------------------------------------------------------------------------------------------- |
| `query`                                    | string                      | the spec asked for                                                                                                           |
| `symbols`                                  | array                       | each definition it names: of a container, every place, or the one of a handle                                                |
| `symbols[]`                                | [symbol](#symbol)           | -                                                                                                                            |
| `symbols[].signature`                      | string?                     | its declaration on one line; none when the file changed since                                                                |
| `symbols[].doc`                            | string?                     | the first line of its comment                                                                                                |
| `symbols[].history`                        | string?                     | what the `ingest-*` commands know about it                                                                                   |
| `symbols[].docs`                           | array                       | where Markdown files mention it                                                                                              |
| `symbols[].incoming`, `symbols[].outgoing` | integer                     | edges to it and from it                                                                                                      |
| `symbols[].pagerank`                       | number                      | how central it is                                                                                                            |
| `passed_over`                              | array                       | the other symbols of the name, all in tests or data files: the answer is not about them                                      |
| `passed_over[]`                            | [symbol](#symbol)           | -                                                                                                                            |
| `candidates`                               | array?                      | when several may be meant, with `usage`: each of them                                                                        |
| `candidates[]`                             | [symbol](#symbol)           | -                                                                                                                            |
| `read_as`                                  | string?                     | the method answered for, `Publish.latest`, where the name asked for says the other kind (`Publish#latest`) and there is none |
| `places`                                   | array                       | the first 20 places of a container that several files open, those of `symbols` first; empty for any other                    |
| `places[]`                                 | [symbol](#symbol)           | -                                                                                                                            |
| `total_places`                             | integer                     | how many there are; 0 for any other symbol                                                                                   |
| `total`                                    | integer                     | how many it names                                                                                                            |
| `truncated`                                | boolean                     | `--limit` cut the list                                                                                                       |
| `unexplained_uses`                         | array                       | the uses of their names that no edge explains                                                                                |
| `unexplained_uses[]`                       | [unexplained](#unexplained) | -                                                                                                                            |
| `nearest`                                  | array?                      | when the name is none here: what it may have been meant to be, nearest first                                                 |
| `nearest[]`                                | [symbol](#symbol)           | -                                                                                                                            |
| `index`                                    | [index](#index)             | the index the answer is from                                                                                                 |

## `relations`

| Field                                      | Type                        | Meaning                                                                                                                                  |
| ------------------------------------------ | --------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| `subject`                                  | [symbol](#symbol)           | the symbol asked about                                                                                                                   |
| `places`                                   | array                       | the first 20 places of a container that several files open, `subject` the first: this answer is about all there are; empty for any other |
| `places[]`                                 | [symbol](#symbol)           | -                                                                                                                                        |
| `total_places`                             | integer                     | how many there are; 0 for any other symbol                                                                                               |
| `read_as`                                  | string?                     | as in [`symbol`](#symbol-1); `Path.join/2` where the name has several functions that differ in how many arguments they take              |
| `overloads`                                | array                       | the other overloads of its name in that file: this answer is not about them                                                              |
| `overloads[]`                              | [symbol](#symbol)           | -                                                                                                                                        |
| `passed_over`                              | array                       | the other symbols of the name, all in tests or data files: the answer is not about them                                                  |
| `passed_over[]`                            | [symbol](#symbol)           | -                                                                                                                                        |
| `candidates`                               | array?                      | when several may be meant, with `usage`: each of them                                                                                    |
| `candidates[]`                             | [symbol](#symbol)           | -                                                                                                                                        |
| `incoming`                                 | array                       | edges to it, at most `--limit`                                                                                                           |
| `incoming[]`                               | [related](#related)         | where from                                                                                                                               |
| `outgoing`                                 | array                       | edges from it, at most `--limit`                                                                                                         |
| `outgoing[]`                               | [related](#related)         | where to                                                                                                                                 |
| `callers`                                  | array                       | the `incoming` that are calls                                                                                                            |
| `callers[]`                                | [related](#related)         | -                                                                                                                                        |
| `callees`                                  | array                       | the `outgoing` that are calls                                                                                                            |
| `callees[]`                                | [related](#related)         | -                                                                                                                                        |
| `total_incoming`, `total_outgoing`         | integer                     | how many there are                                                                                                                       |
| `truncated`                                | boolean                     | `--limit` cut one of the lists                                                                                                           |
| `uncertain_incoming`, `uncertain_outgoing` | integer                     | edges that are only guesses, left out without `--allow-heuristic`                                                                        |
| `unexplained_uses`                         | array                       | the uses of their names that no edge explains                                                                                            |
| `unexplained_uses[]`                       | [unexplained](#unexplained) | -                                                                                                                                        |
| `nearest`                                  | array?                      | when the name is none here: what it may have been meant to be, nearest first                                                             |
| `nearest[]`                                | [symbol](#symbol)           | -                                                                                                                                        |
| `index`                                    | [index](#index)             | the index the answer is from                                                                                                             |

## `impact`

Exit 1: no such symbol, or `not_indexed`, `cut` or `test_files_over_limit` is not empty. The rest of the answer stands.

| Field                      | Type                        | Meaning                                                                                                                |
| -------------------------- | --------------------------- | ---------------------------------------------------------------------------------------------------------------------- |
| `depth`                    | integer                     | how many hops were followed                                                                                            |
| `changed`                  | array                       | the symbols that change; every one a name given has, and every place of a container                                    |
| `changed[]`                | [symbol](#symbol)           | -                                                                                                                      |
| `dependents`               | array                       | what depends on them, nearest first, at most `--limit`                                                                 |
| `dependents[]`             | [symbol](#symbol)           | -                                                                                                                      |
| `dependents[].depth`       | integer                     | hops from the change                                                                                                   |
| `dependents[].via`         | string                      | the edge that led there                                                                                                |
| `dependents[].heuristic`   | boolean                     | a guessed edge is on the way                                                                                           |
| `dependents[].candidates`  | integer?                    | how many definitions the use that proves it can mean, with `proven_by`                                                 |
| `dependents[].proven_by`   | string?                     | `every_candidate`: each of those is changed, or depends on the change                                                  |
| `files`                    | array                       | every file with one of either                                                                                          |
| `files[]`                  | string                      | a path                                                                                                                 |
| `tests`                    | array                       | every test file among them, and the proven ones past the depth. Empty is "none found", never "none": see `tests_known` |
| `tests[]`                  | string                      | a path                                                                                                                 |
| `tests_known`              | string                      | what `tests` is worth: `proven`, `possible`, `unknown` or `none_indexed` ([mcp.md](mcp.md#what-is-known-of-the-tests)) |
| `possible_tests`           | array                       | test files that may run the change and that no proven edge reaches                                                     |
| `possible_tests[].path`    | string                      | a path                                                                                                                 |
| `possible_tests[].lines`   | array                       | where it writes the name, 1-based; empty for a guess over several hops, and for one of very many                       |
| `possible_tests[].lines[]` | integer                     | a line                                                                                                                 |
| `possible_tests[].why`     | string                      | `unexplained_use`, `guessed_edge`, `instance`, `string` or `bounded_prefix`                                            |
| `test_files_unread`        | integer                     | test files that may write a changed name and were not read: with some, `possible_tests` may be short                   |
| `test_files_over_limit`    | array                       | unresolved test candidates over the 4 MiB index limit                                                                  |
| `test_files_over_limit[]`  | string                      | a workspace-relative path                                                                                              |
| `test_walk_cut`            | boolean                     | the deadline, or how many edges the walk to the tests looks at, ended it: `tests` may be short                         |
| `test_names_not_checked`   | integer                     | changed symbols whose names were not looked for in tests: those past the first 50                                      |
| `total`                    | integer                     | how many dependents there are                                                                                          |
| `truncated`                | boolean                     | `--limit` cut `dependents`; `files` and `tests` are whole                                                              |
| `deeper`                   | boolean                     | more lie beyond `--depth`                                                                                              |
| `uncertain`                | integer                     | dependents by a guess, left out without `--allow-heuristic`                                                            |
| `risk`                     | object                      | how much to look at before the change                                                                                  |
| `risk.level`               | string                      | `low`, `medium` or `high`                                                                                              |
| `risk.fan_in`              | integer                     | how many symbols use the changed ones directly                                                                         |
| `risk.exported`            | boolean                     | one of the changed is public API                                                                                       |
| `risk.tests`               | integer                     | how many `tests` has: 0 is "none found". The level goes by proven tests alone                                          |
| `not_indexed`              | array                       | files of the diff the index does not have                                                                              |
| `not_indexed[]`            | string                      | a path                                                                                                                 |
| `taken_whole`              | array                       | files of the diff that do not have its lines, as they were indexed: every definition of them is taken as changed       |
| `taken_whole[]`            | string                      | a path                                                                                                                 |
| `cut`                      | array                       | files at which the diff is cut short: it has fewer lines than its header counts                                        |
| `cut[]`                    | string                      | a path                                                                                                                 |
| `gone`                     | array                       | definitions that the diff renames, deletes or leaves behind with a moved file: the index has none of them              |
| `gone[].name`              | string                      | its qualified name                                                                                                     |
| `gone[].kind`              | string                      | `function`, `method`, ...                                                                                              |
| `gone[].path`              | string                      | the file that had it                                                                                                   |
| `gone[].line`              | integer                     | where it stood before the diff, 1-based; 0 where the diff does not say                                                 |
| `gone[].certain`           | boolean                     | false: one of that name is still there, and may be it: the diff shows too little of the file, or they are overloads    |
| `gone[].uses`              | array                       | where code still writes its name, and nothing proves that it means something else                                      |
| `gone[].uses[].path`       | string                      | a path                                                                                                                 |
| `gone[].uses[].line`       | integer                     | a line                                                                                                                 |
| `gone_unread`              | integer                     | files of the diff that took too long to read for that: what is gone from them is not in `gone`                         |
| `gone_cut`                 | boolean                     | the time ended before every file was asked who still writes those names: `gone[].uses` may lack some                   |
| `unexplained_uses`         | array                       | what the symbols without a proven dependent leave open                                                                 |
| `unexplained_uses[]`       | [unexplained](#unexplained) | -                                                                                                                      |
| `names_not_checked`        | integer                     | changed symbols with one, whose names were looked for in tests alone: `relations` has their `unexplained_uses`         |
| `nearest`                  | array?                      | when the name is none here: what it may have been meant to be, nearest first                                           |
| `nearest[]`                | [symbol](#symbol)           | -                                                                                                                      |
| `index`                    | [index](#index)             | the index the answer is from                                                                                           |

## `affected`

Exit 1: a test may be missing from `paths` ([cli.md](cli.md#test-selection-in-ci)). `truncated` is
true, `deeper` is and `all` is not, `tests_not_indexed`, `test_files_over_limit`, `too_large` or `cut` is not empty,
`index.pending_files` is not 0, or `all` is true and `total` 0.

| Field                     | Type              | Meaning                                                                                                          |
| ------------------------- | ----------------- | ---------------------------------------------------------------------------------------------------------------- |
| `paths`                   | array             | the test files to run: `sure`, then the others by path; with `--sure` those alone; at most `--limit`             |
| `paths[]`                 | string            | a path                                                                                                           |
| `total`                   | integer           | how many there are of them                                                                                       |
| `truncated`               | boolean           | `--limit` cut `paths`                                                                                            |
| `all`                     | boolean           | nothing bounds the change (`not_indexed`, `cut`, `doubts`): `paths` is, without `--sure`, every test file        |
| `sure`                    | array             | of the test files, those that proven edges alone tie to the change, the nearest first, whatever `all`            |
| `sure[]`                  | string            | a path                                                                                                           |
| `by_association`          | array             | classes with an association to what changed: a test that only names one is not in `sure` for that                |
| `by_association[]`        | [symbol](#symbol) | -                                                                                                                |
| `deeper`                  | boolean           | more depends on the change beyond `--depth`: a test there is in `paths` only when `all` is true                  |
| `not_indexed`             | array             | files given that the index does not have                                                                         |
| `not_indexed[]`           | string            | a path                                                                                                           |
| `taken_whole`             | array             | files of the diff that do not have its lines, as they were indexed: every definition of them is taken as changed |
| `taken_whole[]`           | string            | a path                                                                                                           |
| `cut`                     | array             | files at which the diff is cut short: it has fewer lines than its header counts                                  |
| `cut[]`                   | string            | a path                                                                                                           |
| `gone`                    | array             | definitions that the diff takes away, with who still writes their names: as of [`impact`](#impact)               |
| `gone[].name`             | string            | its qualified name                                                                                               |
| `gone[].kind`             | string            | `function`, `method`, ...                                                                                        |
| `gone[].path`             | string            | the file that had it                                                                                             |
| `gone[].line`             | integer           | where it stood before the diff, 1-based; 0 where the diff does not say                                           |
| `gone[].certain`          | boolean           | false: one of that name is still there, and may be it: the diff shows too little, or they are overloads          |
| `gone[].uses`             | array             | where code still writes its name, and nothing proves that it means something else                                |
| `gone[].uses[].path`      | string            | a path                                                                                                           |
| `gone[].uses[].line`      | integer           | a line                                                                                                           |
| `gone_unread`             | integer           | files of the diff that took too long to read for that: with one `all` is true                                    |
| `gone_cut`                | boolean           | the time ended before every file was asked who still writes those names: `all` is true then                      |
| `tests_not_indexed`       | array             | those of them that are on disk and may be a test: none of them is in `paths`                                     |
| `tests_not_indexed[]`     | string            | a path                                                                                                           |
| `too_large`               | array             | source over the size limit with a name that the change reaches or, with `all`, a test's path: not in `paths`     |
| `too_large[]`             | string            | a path                                                                                                           |
| `test_files_over_limit`   | array             | unresolved test candidates over the 4 MiB index limit, not in `paths`                                            |
| `test_files_over_limit[]` | string            | a workspace-relative path                                                                                        |
| `unlisted`                | array             | programs beside the tests that no runner is given (a `run.sh`), and that are not in `paths`                      |
| `unlisted[]`              | string            | a path                                                                                                           |
| `documents`               | array             | changed Markdown files: a test that reads one is in `paths` only when `all` is true                              |
| `documents[]`             | string            | a path                                                                                                           |
| `doubts`                  | array             | what the change reaches, and no code here shows all that leads to: those found before `all` was sure             |
| `doubts[]`                | [symbol](#symbol) | -                                                                                                                |
| `doubts[].why`            | string            | `entry_point`, `test_support`, `unused_file` or `unread_uses`                                                    |
| `doubts[].proven`         | boolean           | certain edges alone lead from the change to it, or to the one function it names, if it is a route                |
| `doubts[].guessed`        | string?           | with `proven` false: the first symbol, or file, on the way there of which a guess says who uses it               |
| `no_test_rule`            | array             | languages with files here whose plugin does not say what a test is: theirs are known by their path               |
| `no_test_rule[]`          | string            | a language's id                                                                                                  |
| `index`                   | [index](#index)   | the index the answer is from                                                                                     |

## `path`

| Field                                                | Type              | Meaning                                                                                                                          |
| ---------------------------------------------------- | ----------------- | -------------------------------------------------------------------------------------------------------------------------------- |
| `found`                                              | boolean           | there is a route; false is exit 1                                                                                                |
| `uncertain_exists`                                   | boolean           | there is one over guessed edges (`--allow-heuristic`)                                                                            |
| `passed_over`                                        | array             | the other symbols of either name, all in tests or data files: the answer is not about them                                       |
| `passed_over[]`                                      | [symbol](#symbol) | -                                                                                                                                |
| `from_places`, `to_places`                           | array             | the first 20 places of a container that several files open: a route may start or end at any there is; empty for any other symbol |
| `from_places[]`, `to_places[]`                       | [symbol](#symbol) | -                                                                                                                                |
| `total_from_places`, `total_to_places`               | integer           | how many there are; 0 for any other symbol                                                                                       |
| `from_read_as`, `to_read_as`                         | string?           | `read_as` of [`symbol`](#symbol-1), for either name                                                                              |
| `candidates`                                         | array?            | when several may be meant by a name, with `usage`: each of them                                                                  |
| `candidates[]`                                       | [symbol](#symbol) | -                                                                                                                                |
| `paths`                                              | array             | the routes, best first: one, or up to `--k`                                                                                      |
| `paths[].hops`                                       | integer           | edges on it                                                                                                                      |
| `paths[].uncertain`                                  | integer           | how many of them are guesses                                                                                                     |
| `paths[].nodes`                                      | array             | from the first symbol to the last                                                                                                |
| `paths[].nodes[]`                                    | [symbol](#symbol) | -                                                                                                                                |
| `paths[].nodes[].edge`, `paths[].nodes[].provenance` | string?           | the edge that led here, as in [related](#related); not on the first                                                              |
| `paths[].nodes[].candidates`                         | integer?          | as in [related](#related)                                                                                                        |
| `paths[].nodes[].certain`                            | boolean?          | that edge is proven                                                                                                              |
| `nearest`                                            | array?            | when the name is none here: what it may have been meant to be, nearest first                                                     |
| `nearest[]`                                          | [symbol](#symbol) | -                                                                                                                                |
| `index`                                              | [index](#index)   | the index the answer is from                                                                                                     |

## `cycles`

| Field        | Type            | Meaning                          |
| ------------ | --------------- | -------------------------------- |
| `cycles`     | array           | each import cycle; any is exit 1 |
| `cycles[]`   | array           | the files of one                 |
| `cycles[][]` | string          | a path                           |
| `index`      | [index](#index) | the index the answer is from     |

## `check-layers`

| Field                                              | Type              | Meaning                                         |
| -------------------------------------------------- | ----------------- | ----------------------------------------------- |
| `violations`                                       | array             | dependencies `ulsp.toml` forbids; any is exit 1 |
| `violations[].from`, `violations[].to`             | [symbol](#symbol) | who depends on what                             |
| `violations[].from_layer`, `violations[].to_layer` | string            | their layers                                    |
| `violations[].edge`                                | string            | the edge between them                           |
| `index`                                            | [index](#index)   | the index the answer is from                    |

## `check-docs`

| Field          | Type            | Meaning                                                |
| -------------- | --------------- | ------------------------------------------------------ |
| `drift`        | array           | names in Markdown that nothing here has; any is exit 1 |
| `drift[].path` | string          | the document                                           |
| `drift[].line` | integer         | the line                                               |
| `drift[].span` | string          | the name as written                                    |
| `index`        | [index](#index) | the index the answer is from                           |

## `explore`, `map`, `trace`, `changes`

These answer in text for a model, laid out as [mcp.md](mcp.md) says.

| Field   | Type            | Meaning                                                                        |
| ------- | --------------- | ------------------------------------------------------------------------------ |
| `text`  | string          | the answer, as the MCP tool gives it, but for its `next:` lines: commands here |
| `index` | [index](#index) | the index the answer is from                                                   |

## `sg`

| Field                                                   | Type            | Meaning                                                                          |
| ------------------------------------------------------- | --------------- | -------------------------------------------------------------------------------- |
| `text`                                                  | string?         | a search: the matches, as `structural_search` gives them                         |
| `truncated`                                             | boolean?        | a search: there are more matches, `--limit` or the time for one answer cut them  |
| `matches`                                               | array?          | `--rules`: every match; any is exit 1                                            |
| `matches[].rule`, `matches[].path`, `matches[].message` | string          | the rule, the file, the rule's message                                           |
| `matches[].line`                                        | integer         | the line                                                                         |
| `files`                                                 | array?          | `--rewrite`: the files changed                                                   |
| `files[]`                                               | string          | a path                                                                           |
| `replaced`                                              | integer?        | `--rewrite`: how many matches                                                    |
| `refused`                                               | array?          | `--rewrite`: files left alone; any is exit 1, or 4 when a file cannot be written |
| `refused[].path`, `refused[].reason`                    | string          | the file; why, and what to do about it                                           |
| `dry_run`                                               | boolean?        | `--rewrite`: nothing was written                                                 |
| `not_written`                                           | array?          | `--rewrite` could not write: every file without the new text, `restored` too     |
| `not_written[]`                                         | string          | a path                                                                           |
| `restored`                                              | array?          | `--rewrite` failed half way: those of them it had written and put back           |
| `restored[]`                                            | string          | a path                                                                           |
| `put_back`                                              | array?          | `--rewrite` found these out of their places, where a killed call had them        |
| `put_back[]`                                            | string          | a path; it is back with the text it had, also where the rewrite was then refused |
| `index`                                                 | [index](#index) | the index the answer is from                                                     |

## `export`

`--json` needs a file: with `-` the export itself is stdout.

| Field            | Type            | Meaning                                         |
| ---------------- | --------------- | ----------------------------------------------- |
| `format`         | string          | `jsonl`, `graphml`, `scip` or `sqlite`          |
| `path`           | string          | the file written                                |
| `nodes`, `edges` | integer         | how many; for `scip`, documents and occurrences |
| `index`          | [index](#index) | the index the answer is from                    |

## `import`

| Field                                                                       | Type            | Meaning                                                           |
| --------------------------------------------------------------------------- | --------------- | ----------------------------------------------------------------- |
| `documents`, `documents_indexed`, `documents_stale`, `documents_unverified` | integer         | in the SCIP index, here too, of other bytes, without their source |
| `definitions`, `definitions_matched`, `definitions_positional`              | integer         | in it, matched by source, matched by position only                |
| `references`, `confirmed`, `settled`, `missing`                             | integer         | in it, proven here, only guessed here, not here                   |
| `unverified`                                                                | integer         | references that cannot be compared: no source                     |
| `positional_confirmed`, `positional_settled`, `positional_missing`          | integer         | those, by position only                                           |
| `index`                                                                     | [index](#index) | the index the answer is from                                      |

## `ingest-cochange`

| Field                        | Type            | Meaning                         |
| ---------------------------- | --------------- | ------------------------------- |
| `commits`, `skipped_commits` | integer         | read, and left out as too large |
| `pairs`                      | integer         | file pairs that change together |
| `index`                      | [index](#index) | the index the answer is from    |

## `ingest-blame`

| Field         | Type            | Meaning                        |
| ------------- | --------------- | ------------------------------ |
| `path`        | string          | the file                       |
| `definitions` | integer         | definitions with an author now |
| `index`       | [index](#index) | the index the answer is from   |

## `ingest-profile`

| Field                                | Type            | Meaning                                                                     |
| ------------------------------------ | --------------- | --------------------------------------------------------------------------- |
| `samples`, `definitions`, `unmapped` | integer         | samples placed, the definitions they are in, samples outside the repository |
| `index`                              | [index](#index) | the index the answer is from                                                |

## `bench`

| Field              | Type    | Meaning                      |
| ------------------ | ------- | ---------------------------- |
| `phases`           | array   | what was timed               |
| `phases[].phase`   | string  | its name                     |
| `phases[].ms`      | number  | the median                   |
| `files`, `symbols` | integer | the size of what was indexed |

## `report`

| Field           | Type    | Meaning                                  |
| --------------- | ------- | ---------------------------------------- |
| `report`        | string  | the file written                         |
| `url`           | string  | the address of the issue form, filled in |
| `gh`            | string  | the command that posts it                |
| `crashes`       | integer | crash files in it                        |
| `include_paths` | boolean | it names files                           |

## `cache ls`

| Field                                  | Type    | Meaning                                                                                                      |
| -------------------------------------- | ------- | ------------------------------------------------------------------------------------------------------------ |
| `base`                                 | string  | the directory of all caches                                                                                  |
| `ttl_seconds`                          | integer | a cache unused for longer is `stale`; 0: never                                                               |
| `bytes`                                | integer | the size of them all                                                                                         |
| `caches`                               | array   | one item per repository                                                                                      |
| `caches[].dir`, `caches[].root`        | string  | the cache, and the repository it is of                                                                       |
| `caches[].engine_version`              | string  | the ulsp version it is of; empty for one from before 1.0                                                     |
| `caches[].bytes`, `caches[].last_used` | integer | its size, and when it was last used (seconds since 1970)                                                     |
| `caches[].state`                       | string  | `fresh`, `stale`, `superseded`, `orphaned`, `replaced`, `in-use` or `skipped` ([cache.md](cache.md#hygiene)) |
| `caches[].reason`                      | string  | why it is that                                                                                               |
| `caches[].removed`                     | boolean | it was deleted                                                                                               |

## `cache prune`

Exit 1: one that should go was left.

| Field                                  | Type    | Meaning                                                                                                      |
| -------------------------------------- | ------- | ------------------------------------------------------------------------------------------------------------ |
| `base`                                 | string  | the directory of all caches                                                                                  |
| `ttl_seconds`                          | integer | a cache unused for longer goes; 0: none by age                                                               |
| `dry_run`                              | boolean | nothing was deleted                                                                                          |
| `removed`, `freed_bytes`               | integer | how many, and how much                                                                                       |
| `caches`                               | array   | one item per repository                                                                                      |
| `caches[].dir`, `caches[].root`        | string  | the cache, and the repository it is of                                                                       |
| `caches[].engine_version`              | string  | the ulsp version it is of; empty for one from before 1.0                                                     |
| `caches[].bytes`, `caches[].last_used` | integer | its size, and when it was last used (seconds since 1970)                                                     |
| `caches[].state`                       | string  | `fresh`, `stale`, `superseded`, `orphaned`, `replaced`, `in-use` or `skipped` ([cache.md](cache.md#hygiene)) |
| `caches[].reason`                      | string  | why it is that                                                                                               |
| `caches[].removed`                     | boolean | it was deleted                                                                                               |

## `help`

| Field                                                          | Type     | Meaning                                                  |
| -------------------------------------------------------------- | -------- | -------------------------------------------------------- |
| `commands`                                                     | array    | the command table: every one, or those asked about       |
| `commands[].name`, `commands[].summary`, `commands[].usage`    | string   | "cache prune", what it does, its line of usage           |
| `commands[].operands`                                          | array    | in order                                                 |
| `commands[].operands[].name`, `commands[].operands[].help`     | string   | -                                                        |
| `commands[].operands[].required`, `commands[].operands[].many` | boolean  | it must be there; it may be several                      |
| `commands[].operands[].choices`                                | array    | the only values; empty: any                              |
| `commands[].operands[].choices[]`                              | string   | -                                                        |
| `commands[].flags`                                             | array    | -                                                        |
| `commands[].flags[].name`, `commands[].flags[].help`           | string   | -                                                        |
| `commands[].flags[].value`                                     | string   | what follows it; "" for a switch                         |
| `commands[].flags[].default`, `commands[].flags[].env`         | string   | when it is not given; the variable that sets that        |
| `commands[].flags[].min`, `commands[].flags[].max`             | integer? | a number's range                                         |
| `commands[].flags[].choices`                                   | array    | the only values; empty: any                              |
| `commands[].flags[].choices[]`                                 | string   | -                                                        |
| `commands[].flags[].required`, `commands[].flags[].repeatable` | boolean  | it must be given; it may be given again                  |
| `commands[].flags[].one_of`                                    | string   | exactly one flag of this group is given; "" for no group |
| `commands[].exit_1`                                            | string   | what exit 1 says; "" when it never does                  |
| `commands[].mcp_tool`                                          | string   | the MCP tool that answers the same                       |
| `commands[].examples`                                          | array    | -                                                        |
| `commands[].examples[]`                                        | string   | -                                                        |
| `exit_codes`                                                   | array    | -                                                        |
| `exit_codes[].code`                                            | integer  | -                                                        |
| `exit_codes[].status`, `exit_codes[].meaning`                  | string   | -                                                        |

## `daemon status`

| Field                                                                                                                                                                                                                              | Type     | Meaning                                                                                                                                                                                  |
| ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `running`                                                                                                                                                                                                                          | boolean  | false is exit 1, and only `socket`, `updates` and `crash` can follow                                                                                                                     |
| `socket`                                                                                                                                                                                                                           | string   | where it listens                                                                                                                                                                         |
| `version`, `mode`                                                                                                                                                                                                                  | string   | of the daemon that answers                                                                                                                                                               |
| `pid`, `uptime_s`, `sessions`                                                                                                                                                                                                      | integer  | -                                                                                                                                                                                        |
| `memory_budget`                                                                                                                                                                                                                    | integer  | the limit it keeps to                                                                                                                                                                    |
| `anon_rss`, `mapped_rss`                                                                                                                                                                                                           | integer? | its own memory, and mapped index files; Linux only                                                                                                                                       |
| `log_records_lost`                                                                                                                                                                                                                 | integer  | what `daemon.log` could not take, on a full disk say                                                                                                                                     |
| `crash`                                                                                                                                                                                                                            | string?  | a line about a crash since the last `status`                                                                                                                                             |
| `updates`                                                                                                                                                                                                                          | object?  | whether this `ulsp` keeps itself up to date; `ulsp doctor` says it in words                                                                                                              |
| `updates.automatic`                                                                                                                                                                                                                | boolean  | it does                                                                                                                                                                                  |
| `updates.held_by`                                                                                                                                                                                                                  | string?  | why it does not: `development_build`, `container`, `manager`, `version_directory`, `read_only`, `environment`, `turned_off`, `pinned`, or `unreadable` when its settings file is damaged |
| `updates.reason`                                                                                                                                                                                                                   | string?  | the same for a person                                                                                                                                                                    |
| `updates.last_check`, `updates.last_result`                                                                                                                                                                                        | string?  | when it last looked for a release (UTC, `2026-12-25T06:30:00Z`), and what came of it                                                                                                     |
| `updates.last_update`                                                                                                                                                                                                              | object?  | the last automatic update                                                                                                                                                                |
| `updates.last_update.from`, `updates.last_update.to`, `updates.last_update.at`                                                                                                                                                     | string   | two versions, and when                                                                                                                                                                   |
| `updates.next_major`                                                                                                                                                                                                               | string?  | a new major version that is out, which it never installs                                                                                                                                 |
| `workspaces`                                                                                                                                                                                                                       | array    | every repository it serves                                                                                                                                                               |
| `workspaces[].root`, `workspaces[].cache_dir`                                                                                                                                                                                      | string   | -                                                                                                                                                                                        |
| `workspaces[].state`                                                                                                                                                                                                               | string   | `cold`, `indexing`, `warm` or `evicted`                                                                                                                                                  |
| `workspaces[].cache_role`                                                                                                                                                                                                          | string   | it writes the cache, or reads what another process writes                                                                                                                                |
| `workspaces[].files_done`, `workspaces[].files_pending`, `workspaces[].memory_bytes`, `workspaces[].sessions`, `workspaces[].last_used_s`, `workspaces[].epoch`, `workspaces[].reloads`                                            | integer  | `last_used_s`: seconds ago                                                                                                                                                               |
| `workspaces[].complete`                                                                                                                                                                                                            | boolean  | everything on disk is in the index                                                                                                                                                       |
| `workspaces[].problem`                                                                                                                                                                                                             | string   | the last failure; "" when none                                                                                                                                                           |
| `workspaces[].watch`                                                                                                                                                                                                               | object   | what the file watch could not do                                                                                                                                                         |
| `workspaces[].watch.degraded`                                                                                                                                                                                                      | boolean  | it rescans instead of watching                                                                                                                                                           |
| `workspaces[].watch.problem`                                                                                                                                                                                                       | string   | why                                                                                                                                                                                      |
| `workspaces[].watch.too_large`, `workspaces[].watch.binary`, `workspaces[].watch.symlinks`, `workspaces[].watch.unreadable`                                                                                                        | integer  | files left out                                                                                                                                                                           |
| `workspaces[].index`                                                                                                                                                                                                               | object?  | once it is loaded                                                                                                                                                                        |
| `workspaces[].index.files`, `workspaces[].index.symbols`, `workspaces[].index.edges`, `workspaces[].index.parse_errors`, `workspaces[].index.unparsed`, `workspaces[].index.failed`                                                | integer  | as in [index](#index)                                                                                                                                                                    |
| `workspaces[].index.languages`                                                                                                                                                                                                     | object   | as in [index](#index)                                                                                                                                                                    |
| `workspaces[].index.languages.<id>.tier`                                                                                                                                                                                           | string?  | -                                                                                                                                                                                        |
| `workspaces[].index.languages.<id>.files`, `workspaces[].index.languages.<id>.symbols`, `workspaces[].index.languages.<id>.parse_errors`, `workspaces[].index.languages.<id>.unparsed`, `workspaces[].index.languages.<id>.failed` | integer  | -                                                                                                                                                                                        |
| `workspaces[].index.failures`                                                                                                                                                                                                      | array    | as in [index](#index)                                                                                                                                                                    |
| `workspaces[].index.failures[].path`, `workspaces[].index.failures[].reason`                                                                                                                                                       | string   | -                                                                                                                                                                                        |
| `workspaces[].index.unparsed_files`                                                                                                                                                                                                | array    | as in [index](#index)                                                                                                                                                                    |
| `workspaces[].index.unparsed_files[].path`, `workspaces[].index.unparsed_files[].reason`                                                                                                                                           | string   | -                                                                                                                                                                                        |
| `workspaces[].index.left_out_source`, `workspaces[].index.left_out[].tracked`, `workspaces[].index.left_out[].source`                                                                                                              | integer  | as in [index](#index)                                                                                                                                                                    |
| `workspaces[].index.left_out`                                                                                                                                                                                                      | array    | as in [index](#index)                                                                                                                                                                    |
| `workspaces[].index.left_out[].path`, `workspaces[].index.left_out[].by`, `workspaces[].index.left_out[].bring_back`, `workspaces[].index.git_index_problem`                                                                       | string   | as in [index](#index)                                                                                                                                                                    |

## `daemon stats`

| Field                                                                                                     | Type     | Meaning                                                                    |
| --------------------------------------------------------------------------------------------------------- | -------- | -------------------------------------------------------------------------- |
| `running`                                                                                                 | boolean  | false is exit 1, and only `socket` follows                                 |
| `socket`                                                                                                  | string   | where it listens                                                           |
| `pid`, `interactive_threads`, `sessions`, `lsp_clients`, `mcp_clients`, `workspaces`, `workspaces_loaded` | integer  | -                                                                          |
| `memory_budget`                                                                                           | integer  | in bytes: loaded workspaces over it are unloaded, the longest unused first |
| `threads`, `anon_rss`, `mapped_rss`, `context_switches`                                                   | integer? | Linux only                                                                 |
| `at_rest`                                                                                                 | boolean  | nothing is loaded and nobody is connected                                  |
| `idle_exit_ms`                                                                                            | integer  | at rest for this long it exits; 0: never                                   |
| `socket_activated`                                                                                        | boolean  | systemd or launchd holds its socket                                        |

## `daemon stop`

| Field     | Type    | Meaning                  |
| --------- | ------- | ------------------------ |
| `running` | boolean | one was; false is exit 1 |
| `socket`  | string  | where it listened        |

## `service install`

`next` is the command that enables them.

| Field                              | Type    | Meaning                                          |
| ---------------------------------- | ------- | ------------------------------------------------ |
| `dry_run`                          | boolean | nothing was written                              |
| `files`                            | array   | the units                                        |
| `files[].path`, `files[].contents` | string  | -                                                |
| `files[].state`                    | string  | `wrote`, `updated`, `unchanged` or `would_write` |

## `service uninstall`

| Field           | Type    | Meaning                     |
| --------------- | ------- | --------------------------- |
| `dry_run`       | boolean | nothing was removed         |
| `files`         | array   | the units that were there   |
| `files[].path`  | string  | -                           |
| `files[].state` | string  | `removed` or `would_remove` |

## `service status`

| Field             | Type     | Meaning                                                                   |
| ----------------- | -------- | ------------------------------------------------------------------------- |
| `manager`         | string   | `systemd` or `launchd`                                                    |
| `manager_running` | boolean  | one runs for this user                                                    |
| `installed`       | boolean  | every unit is there; false is exit 1                                      |
| `enabled`         | boolean? | a connection starts the daemon; left out under launchd, which alone knows |
| `files`           | array    | the units                                                                 |
| `files[].path`    | string   | -                                                                         |
| `files[].state`   | string   | `installed`, `differs` or `not_installed`                                 |
| `socket`          | string   | where it is expected                                                      |
| `socket_present`  | boolean  | it is there                                                               |

## `install`, `uninstall`

| Field               | Type    | Meaning                                   |
| ------------------- | ------- | ----------------------------------------- |
| `dry_run`           | boolean | nothing was written                       |
| `clients`           | array   | in the order given                        |
| `clients[].client`  | string  | its name                                  |
| `clients[].files`   | array   | the files its setup is in                 |
| `clients[].files[]` | string  | a path                                    |
| `clients[].report`  | string  | what was done, for a person               |
| `project`           | object? | with `--project`; `clients` is empty then |
| `project.file`      | string  | the repository's `.mcp.json`              |
| `project.report`    | string  | what was done, for a person               |

## `plugin install`, `plugin update`, `plugin remove`, `plugin list`

| Field                                                                                       | Type   | Meaning                                                                                          |
| ------------------------------------------------------------------------------------------- | ------ | ------------------------------------------------------------------------------------------------ |
| `lockfile`                                                                                  | string | where the pins are                                                                               |
| `plugins`                                                                                   | array  | what it pins now                                                                                 |
| `plugins[].name`, `plugins[].git`, `plugins[].ref`, `plugins[].commit`, `plugins[].content` | string | `content` is the hash of its files                                                               |
| `plugins[].state`                                                                           | string | `installed`, `missing`, `modified`, `unmigrated`, or `refused`: made for another version of ulsp |

## `plugin check`

| Field                            | Type    | Meaning                                                   |
| -------------------------------- | ------- | --------------------------------------------------------- |
| `name`, `version`, `description` | string  | as `plugin.lua` says                                      |
| `languages`, `queries`           | array   | what it brings                                            |
| `languages[]`, `queries[]`       | string  | an id, a query's name                                     |
| `callbacks`                      | integer | how many functions it has                                 |
| `provisional`                    | array   | what it uses that a minor release may change              |
| `provisional[]`                  | string  | a key of `plugin.lua` ([schema.md](../plugins/schema.md)) |

## `update`

`--auto run` answers `updated` or `up_to_date` as well, or why it did nothing: `held` (what holds
it is in `updates` of [`daemon status`](#daemon-status)), `not_due`, `busy` (another ulsp is
updating) or `failed` (exit 4).

| Field                  | Type    | Meaning                                                                                                                           |
| ---------------------- | ------- | --------------------------------------------------------------------------------------------------------------------------------- |
| `outcome`              | string  | `up_to_date`, `available`, `verified` (`--dry-run`), `updated`, `rolled_back`, `auto_on`, `auto_off`, `notice_on` or `notice_off` |
| `path`                 | string  | this binary; for `--auto on`, `--auto off` and `--notice`, the settings file                                                      |
| `manager`              | string? | `none`, or who owns the binary: `npm`, `homebrew`, `scoop`, `winget`, `system`                                                    |
| `installed`, `release` | string? | the version here, and the one found                                                                                               |
