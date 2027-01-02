# LSP front-end

The editor surface, and the protocol LSP-native agents (Claude Code's LSP tool,
OpenCode, Helix) speak. Code: `engine/src/lsp/`. Run it:
`ulsp serve --lsp` (through the shared daemon; `--no-daemon` for one process per session,
[ADR 0013](../architecture/decisions/0013-process-modes-daemon-and-runner.md)).
Plan: [slice 15](../plans/2026/12/07/101-finish-engine-replace-codegraph/15-lsp-surface.md).

## Shape

| Layer                 | Lives in                               | Does                                                                                                     |
| --------------------- | -------------------------------------- | -------------------------------------------------------------------------------------------------------- |
| `LspServer`           | `ulsp_engine` (`lsp/server.cpp`)       | lifecycle, `positionEncoding` negotiation, workspace folders, the text store (didOpen/Change/Save/Close) |
| `Backend` (interface) | `engine/include/engine/lsp/server.hpp` | every method past text sync; handed in by the binary, as the MCP server is handed its tools              |
| `make_index_backend`  | `ulsp_index` (`lsp/*.cpp`)             | the implementation over tree-sitter, the open-document overlay and each folder's `IndexSnapshot`         |

The split exists because `ulsp_index` links `analysis/` and the engine cannot.
Without a backend the server is lifecycle plus text sync (the fuzz target uses that).

## Lifecycle and transport

`Content-Length` framing over stdio (`transport/framing`). `initialize` negotiates
`positionEncoding` (utf-8, then utf-32, else utf-16), captures `workspaceFolders`
(or the deprecated `rootUri`) and answers the capabilities below, before the folders are
open: opening one reads the disk, so a worker does it. `shutdown` then
`exit` is exit code 0; `exit` without `shutdown` is 1, through the daemon too. When the shared daemon
goes, so does the server, with 4, or 1 when the daemon was told to stop: the editor starts another and
sends its documents, whose unsaved text no other daemon has
([daemon.md](daemon.md#a-session-outlives-its-daemon)). `$/cancelRequest` fires the
request's stop token: a running handler stops at its next check and answers
`RequestCancelled` (-32800); a queued one never starts.

## Positions

Every inbound `Position` is converted to a UTF-8 byte the moment a handler reads
it, and every outbound byte back to the negotiated encoding, in
`engine/src/lsp/wire.{hpp,cpp}` — nowhere else
([position-encoding.md](position-encoding.md)). A column inside a character (half
a surrogate pair) is `InvalidParams`; a column past a line clamps before its line
ending; a line past the end clamps to end of file. Disk text that changed since
the index read it can put an indexed offset inside a character: outbound, it backs
off to the character's start rather than emit a position no client can use.

## The overlay: open buffers win

Each open document keeps an incremental tree on its lane (one worker per document
URI, so its edits and its requests run in order) and publishes an immutable
`DocView` after every change. Every 50th edit and every `didSave` reparse in full:
an incremental tree-sitter parse is not guaranteed to equal a fresh one, and
`engine_lsp_incremental_test` holds the two equal.

For an open file the buffer is the truth. An indexed definition in it is re-found
in the buffer's facts by identity (qualified name, kind, ordinal —
[ADR 0009](../architecture/decisions/0009-symbol-key-and-wire-identity.md)), and references in
open files are re-read from their buffers. The index itself follows the disk
through its watcher; editors and agents that write files see changes without any
`didChange` ([filesystem-changes.md](filesystem-changes.md)).
A request about a file that is not open reads it from the disk, by the rule of the index: a regular
file of at most 4 MiB. Any other (a pipe, a directory) is refused, and the message says why.
`workspace/didChangeWatchedFiles` is a hint that asks each index to integrate now.

An edge of the graph was proved of the text the index read. In a buffer that holds another, a
reference goes on meaning what it did while it stands as it did: in the same definition, written the
same way, on a value of the same type, below the same statements that say what its name is, and with
the names of the file from where they came. So a comment above it changes nothing, nor do sorted
imports; `from b import f` for `from a import f` does, and so does Python's `f()` once it has moved
from between the two to below them. What any other reference means its own text says, for a jump,
`references` and a rename alike (`engine/src/lsp/unsaved.hpp`); where the text does not tell, it is a
guess, and a rename refuses.

Everything that has two ends goes by that same answer: who calls whom, what a type is built on, what
implements it, where an import leads and what completion offers behind a dot. The graph says it of the
files whose text was indexed; of a buffer that holds another each reference is asked what it means
there, as the jump at it is (`resolve` in `engine/src/lsp/asked.hpp`, the ends in
`engine/src/lsp/ends.hpp`). So a call that was typed a second ago is in the hierarchy, from both its
ends, and so are a function and a class that no saved file has. A call for which nothing speaks but
its name is not: the jump offers what is called so, the hierarchy waits for the save. To stand in a
class that has the name proves nothing for a call on something else: `other.open()` there is the
class's own `open` where the text says that `other` is of the class, another's where it says so, and
else a guess, which stops a rename (`engine/src/lsp/in_sight.hpp`). Of a class that has two of the
name the place says which: `static open()` is asked of the type, an overload is passed as many
arguments as it takes (`engine/src/lsp/told_apart.hpp`), and in Java and PHP `other.map` is the field
and `other.map()` the method. An overload whose parameters were changed is the one that it was while
there are as many of the name as there were; with one more or less nobody tells which of them it is, and
what was proven of it is a guess.

Within a file that nobody changed a jump is of its place too: the edges of a function are of all that
it writes, and of two methods called `open` in `till().open(); door().open()` each call goes to its
own.

What a buffer says of types is not carried into other files, which have the types of the index until
it is saved. Where a name comes from is: once a definition was cut out of one buffer and typed into
another, `from a import run` in a saved file leads through both. So each saved file that has the name
by way of a buffer which has it from elsewhere since, or no more, is asked at each place what that
means now, as if it were new (`engine/src/lsp/led_files.hpp`).

In Rust the path of an `impl` says whose trait it is of, and a `use` in another file may be on the way:
once one was typed or taken away, what implements a method is worked out by the paths again, also of
files that nobody touched (`engine/src/lsp/rust_traits.hpp`), and a rename of a method for which the
index still says otherwise refuses.

A document that the index has not at all, one that was never saved (`:e new.ts`) or whose file was
deleted while it is open, is asked at each place that writes a name what that means there
(`engine/src/lsp/unsaved_uses.hpp`). So are all that hold unsaved text about a definition that only one
of them has. For everything else it is a file among the others: its imports are links, its classes
implement, its functions call and are called, and an import of it leads there in TypeScript, JavaScript
and Python (`engine/src/lsp/files_now.hpp`). Whoever asks what open texts say asks all of them,
`unsaved_documents()`, and not those alone that the index has under another text. A type or a function
that was given another name by hand is the one that it was, while it stands where it stood and the rest
of it reads as it did (of a body of a few words: is as long as it was), or a type has one of its members
still: its members keep the uses that the index has of them, and `references` of the thing itself are the
uses in the open documents, by its new name, and those of the index by the old
(`engine/src/lsp/renamed_defs.hpp`). One that was deleted and another that was typed are two, and so are
one that was given another name and other lines before the save: the old uses are not listed as those of
the new name then.

Diagnostics do not wait for an index. What only the index knows, the
[layer warnings](config.md#layers), is missing from those published while it was not complete:
the first load, a reload, a large checkout. Such a document is looked at once more when the
index is complete, and published again for the same version only if there is something to add
or to take back.

### When a change cannot be applied

A `didChange` that is refused (no higher version, a position inside a character, a message that is not
one) leaves the server with a text that the editor does not show, and the next change is of a text that
is not here. So nothing is said of that document from then on: a request about it answers
`ContentModified` (-32801), and so does one whose result is read as [all there
is](#while-the-index-is-not-complete), in its folder. The user is told once, with
`window/showMessage`. Its whole text puts it back: a `didOpen`, a second one too, or a change without a
range. After `didClose` the file on the disk counts.

### Pushed or pulled

A client that says in `initialize` that it can ask for diagnostics (`textDocument.diagnostic`: VS Code,
Neovim, OpenCode) is pushed none, or it would show each twice. Any other is pushed them as ever, and is
answered too when it asks. The id of a report is a hash of what it says, so the server keeps no list
per document, and an edit that changes nothing that is said costs the client nothing.

A pull has the layer warnings that the index can give at that moment: while it is not complete those of
what it has read so far, and none of a text that is not saved. When a save or the end of a load has more
to say of a document, or less, than its client was told, the server sends one
`workspace/diagnostic/refresh`, to a client that takes it (`workspace.diagnostics.refreshSupport`). A file
that the client asked about and did not open is looked at too, and for another text on the disk as well:
the last 16 of them, for nothing says when such a file is shown no longer.
`workspace/diagnostic` is not served: a list of every file that does not parse, in a clone of anything,
is mostly of files that nobody means to fix.

### What a request waits for

A document's messages run in the order they came, so a request always has the text of the
document it names. One that reads others too (every method that gives places or names of
other files: rename, references, the hierarchies, completion, hover) starts once each
`didOpen`, `didChange`, `didSave` and `didClose` sent before it, of any document, is done.
It waits in the session, on no worker. Which methods those are is one table,
`engine/src/lsp/method_reads.hpp`; a method without a row in it does not register.

So an edit of one document that is itself behind a slow request of that document holds up
the requests that read others, and an edit sent after a request may be in its answer.
`rename` says of which text its edits are: with the client's
`workspace.workspaceEdit.documentChanges`, it answers `documentChanges`, each with the
document's version (`null`: the file on disk), else `changes`. When a document was edited,
opened or closed while the answer was worked out, whichever it is, `rename` and
`willRenameFiles` answer `ContentModified` (-32801) and nothing is to be changed: a place
found in one text is nowhere in the next, or somewhere else. So does the `rename` of what is only
in an open document when a file was indexed meanwhile, but not for one of which nothing is indexed.
And so does a `rename` when a file that has the name is not on the disk as the index read it: the
watcher tells of a write late, or not at all once its limit is reached.

### While the index is not complete

A result has no place for "so far": an empty list says that nothing is there, and a list of
references that these are all. So while files wait to be indexed, a method answers by what its
result claims. The same table says which that is (`Claims`), for each method, and
`engine_lsp_unfinished_test` asks every row.

| The result                                                       | Methods                                                                                                                                                                     | Meanwhile                                                                                                      |
| ---------------------------------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------------------------- |
| is about the document alone, or says itself how far the index is | symbols, folding, tokens, highlights, `diagnostic`, `codeLens` (no count at all), `documentLink`, `prepareRename`, `ulsp/status`, `ulsp/settle`, `ulsp/explore` (`partial`) | as ever                                                                                                        |
| finds something, or nothing                                      | `definition`, `declaration`, `typeDefinition`, `hover`, `signatureHelp`, `prepare*Hierarchy`, `workspace/symbol`, `completion`                                              | what is found; for nothing `ContentModified` (-32801), which editors do not show; completion is `isIncomplete` |
| is read as all there is                                          | `references`, `implementation`, `rename`, `willRenameFiles`, the calls and types of a hierarchy, `ulsp/impact`                                                              | `RequestFailed` (-32803), found or not                                                                         |

The message has the reason and the way out: `the index of file:///srv/repo is not complete: 3544 files
not indexed yet`, `ask again shortly, or wait with ulsp/settle`. A local is its document's alone: its
references and its rename are answered at any time, but for a parameter, which a call may name. So is
a position with no name at it: nothing is the whole answer there. A few
changed files (up to 256) are no backlog: they are indexed for the answer.

## Workspace folders

A change of the folders — those `initialize` names, then each
`workspace/didChangeWorkspaceFolders` — runs on a worker, one at a time and in order.
Every message handled on a worker that the client sent after it waits until it is done, in
the session and on no worker (`rpc::Dispatcher::run_ahead`); `shutdown` and `exit` wait for
nothing. A malformed folder URI is refused at once, with the whole change; a folder that
does not open (no such directory, a home directory that is [no project](cli.md#which-repository),
an `ulsp.toml` that is wrong or cannot be read) is that folder's `problem` in `ulsp/status`, and the others open. So is one whose workspace does
not load (an `ulsp.lock` that is wrong). Each request tries again, one load at a time, and
the first one after the fix starts what the first load would have been.

Such a problem is also shown to the user, who reads no `ulsp/status`: `window/showMessage`, an error
when the folder answers nothing and a warning when it goes on as before (a settings file broken while
it was in use, whose earlier settings hold). It comes with the first request after it and once: again
only for another problem, or for one that had gone. Editing `ulsp.toml` from one mistake to the next
shows each of them.

Each folder has an index of its own, and `references`, the hierarchies and `rename` answer from the
one that the document is in: what a file of another folder uses of it is not among the references.
A rename writes in another folder one thing, the statement of a script that takes the name from the module
that declares it with `export`: `import { sum as total } from '../shop/total'`, and nothing else in that file
has to change. For any other way it is refused, with the places (`engine/src/lsp/other_folders.hpp`): a file or
an open document of another folder that imports from this one, or is of its package, and writes the name where
its own index does not know it; one that hands on all of a module, `export * from`; a method there that
overrides one that is renamed, is overridden by it, or would be by the new name; and while the index of
another is not complete, or something in it cannot be read. An import leads here by its path
(`../shop/total`, or `../shop`, the folder itself), by the name of a package of this folder, or when it
says the name of the folder, of the file or of a directory around that, and its own index does not know
the module. What a file of the other folder hands to its neighbours as a value, `export const till = new
Till()`, is not followed. To rename in both, open the folder that has both.

Every folder is a workspace leased from the process's registry until it is removed and no
request uses it any more
([ADR 0015](../architecture/decisions/0015-lazy-workspaces-and-cross-process-sharing.md)):
the same `session::WorkspaceHost` an agent's MCP session on that root uses, so an
editor and an agent share one index per process. Adding a folder starts its load,
from the engine cache or, when nobody ran `ulsp init`, indexed in the background. A
request never waits for that first load: until it is complete, a method answers from the
open documents and what is integrated so far, or says that it
[cannot know yet](#while-the-index-is-not-complete), and `ulsp/status` says `loading`. A
workspace unloaded later (unused for an hour, or over the memory budget) reads `evicted`
there, and the next request waits for its reload
([daemon.md](daemon.md#idle-offload)).
`workspace/didChangeWorkspaceFolders` adds and removes folders. The workspace of a removed
one that no other client uses is unloaded after the grace period.

## Methods

| Wave | Method                                                      | Answer                                                                                                                                                                                                                                                                                         |
| ---- | ----------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| L2   | `textDocument/documentSymbol`                               | definitions, nested by parent (flat `SymbolInformation` when the client lacks hierarchical support)                                                                                                                                                                                            |
| L2   | `textDocument/foldingRange`                                 | multi-line definitions and blocks, comment runs (`comment`), import runs (`imports`)                                                                                                                                                                                                           |
| L2   | `textDocument/selectionRange`                               | named syntax nodes from the cursor out to the file                                                                                                                                                                                                                                             |
| L2   | `textDocument/semanticTokens/full`, `/full/delta`, `/range` | from the plugin's `highlights.scm`; standard token types; never overlapping, split per line                                                                                                                                                                                                    |
| L2   | `textDocument/publishDiagnostics` (push)                    | ERROR / MISSING nodes, plus certain Tier 3 type errors, published 150 ms after a document's last change, for that version; none to a client that announces `textDocument.diagnostic`                                                                                                           |
| L2   | `textDocument/diagnostic` (pull)                            | the same of the text that was sent last, with no wait; `unchanged` where `previousResultId` names a report that says the same ([below](#pushed-or-pulled))                                                                                                                                     |
| L3   | `definition`, `declaration`                                 | a local or a parameter from the document alone (below); else proven index edges, then a same-name definition visible in the file that the text there can mean, then same-name definitions anywhere (uncertain)                                                                                 |
| L3   | `typeDefinition`                                            | the type a lexical binding names (`x: Foo`, `new Foo()`); null when the type is not known                                                                                                                                                                                                      |
| L3   | `implementation`                                            | `implements` / `extends` / `overrides` edges into the symbol                                                                                                                                                                                                                                   |
| L3   | `references`                                                | every use of a local or a parameter; else the index's reference sites (with open buffers re-read), each place once; `includeDeclaration` honoured                                                                                                                                              |
| L3   | `documentHighlight`                                         | the uses of a local; else the name's occurrences in the document that mean no local; definitions and writes `Write`, uses `Read`                                                                                                                                                               |
| L3   | `prepareRename`, `rename`                                   | refuses (`RequestFailed`, sites listed) unless every site is proven; see below                                                                                                                                                                                                                 |
| L3   | `workspace/willRenameFiles`                                 | the edits that keep the imports on a file or folder an editor is about to move, or null; see below                                                                                                                                                                                             |
| L3   | `workspace/symbol`                                          | the index's ranked search (trigram, BM25, prefix) across every folder, 100 at most, and the protocol has no field that says there are more; for an empty query, which asks for every symbol, the 100 that the code uses most                                                                   |
| L3   | `callHierarchy/*`, `typeHierarchy/*`                        | `calls` / `instantiates` and `extends` / `implements` edges, of a buffer what its text says; items carry `data` (file, qualified name, kind, ordinal, an overload's parameters) to re-find them in a newer text                                                                                |
| L4   | `hover`                                                     | the definition's signature and doc comment, or the line that declares a local; a type only when a Tier 3 rule knows it — never a guess                                                                                                                                                         |
| L4   | `signatureHelp`                                             | the callee's signature span, parameters split at top-level commas, active parameter by comma count                                                                                                                                                                                             |
| L4   | `completion`                                                | behind a member operator the receiver's members, or nothing (below); in an import the modules the workspace knows; nothing in a string or a comment; else locals in scope, file definitions, imported names, workspace symbols by prefix, plugin keywords and snippets (grammar keywords else) |
| L5   | `documentLink`                                              | each import that leads to a file of the workspace, a `.pyi` too, as the jump at it goes                                                                                                                                                                                                        |
| L5   | `codeLens`                                                  | `N references` on functions, methods, classes, interfaces and types: as many as `references` lists there, in unsaved text too                                                                                                                                                                  |

A C or C++ function, or a C++ class, declared in a header and defined once is one symbol
([ADR 0020](../architecture/decisions/0020-one-cpp-function-several-declarations.md)):
`definition` gives both places, `references`, `callHierarchy` and `codeLens` answer
the same from either, and `rename` edits both.

**A file that moves** has the plan of the MCP tool `rename`, over the open buffers
([mcp.md](mcp.md#moving-a-file)), one that was never saved or that git ignores too. A symbolic link
moves by itself: who imports it by its name follows, and who imports the file it leads to stays. File
filters ask for it: the languages whose imports name files, those where the place of a file says what it
declares, and every folder. A file of another kind that moves alone (`logo.svg`, `art.bin`) is not asked
about, so `import logo from "./logo.svg"` stays as it is, and nothing says so. The editor moves the files
itself, whatever is answered, so a `window/showMessage` says what is not followed: an import that no spelling keeps, one that nothing
here can place and that may be of it (`@/till`), a string of the moved file that names something from
the old place alone (`vi.mock("./dep")`), a file whose place says what it declares (Go, Java, Rust), a
`.d.ts` or a `.pyi` that stays when the file it is of moves, a file that nobody can read and that has the
name in it, a move from one workspace folder to another. Places elsewhere that write the path and are no
import (`jest.mock("./till")`) are not looked for here, as the tool does, nor is an import that goes
through a symbolic link to a directory.

**Locals and parameters** are answered by the language's `locals` query
([authoring.md](../plugins/authoring.md#locals-captures)) over the open buffer, the
same way in every language: `definition`, `references`, `documentHighlight`,
`prepareRename`, `rename` and completion of names in scope. Their rename is checked on
its own result: the edits are made on a copy, read again, and every name in the
document must still mean what it meant. A new name that is taken there, that a closure
reads, or that is a keyword is refused, naming the lines; so is a local whose name
may mean something else at a place (`sizes{total: 1}` in Go), one that is a member too
(`constructor(private store: Store)`), and a name of the whole file. A parameter that
callers name (`total(items=1)`) is renamed in the calls proven to be of its function,
and refused when one is not.

**The file of a public type of Java goes along**, as [the MCP tool](mcp.md) renames it: the answer has
`{"kind": "rename"}` behind the edits in `documentChanges`, for a client that says in `initialize` that it
renames files (`workspace.workspaceEdit.resourceOperations`: VS Code, Neovim, Helix). For any other the
rename is refused, and so it is where the file is not saved yet or another has its new name. The file of
Rust's `mod title;` is not moved: that rename is refused and the tool does it. What an autoloader finds
by its file (Rails, PSR-4) is not moved either, and not told of here as the tool does.

**A name that says two things.** `path` of `const { path } = route` binds a variable and
reads a property. `definition` goes to the property when the type of `route` is known (from
its declaration or its annotation), to the variable otherwise; `references` and `rename`
are the variable's. A key alone (`path` of `{ path: where }`) is never a variable. Swift's
`if let title {` goes to the `title` it unwraps, Rust's `Point { x }` to the field. A JSX
tag in lower case is an entry of `IntrinsicElements`: `definition` goes there from the
opening and the closing tag, or nowhere when the workspace has none, never to the tag, and a
rename of that entry is refused while tags spell it. Two things are not read: a type
that only the context gives (the parameter of a callback), and names more than one
pattern deep in an assignment (`({ a: { b } } = all)`), which count as declared there.

**Imports of TypeScript and JavaScript.** From the string that names a module (`import`, `export`,
`import("./till")`, `require("./till")` unless something here is called `require`) `definition` goes
to the start of its file, and nowhere when the workspace has none: never to a definition that is
called like it. From a name in the statement,
and from a use that only an alias or a default gives (`build()` after `import { make as build }`), it
goes to what the module exports so, through what that hands on; from a name of a whole module
(`import * as till`) to the file. A name taken from a module that is not of the workspace
(`readFile` of `node:fs`, and `fs.readFile`) goes to what a `declare module` says of it, else
nowhere. `new Till(3)` has two answers, the class and then the constructor it runs, its own or the
nearest base's, as TypeScript's own server gives them; `new shop.Till(3)` has the class alone, for
the index reads a member there and no construction.

In Python it goes to the file from each name of `store.tills` in an import (`store` is the package's
`__init__.py`) and from a name that an import binds to a module (`tills.open()`), and from
`from store import Till as Base`, at either name and where `Base` is used, to that `Till`, through
the imports of the packages between. It looks as Python does: at the last statement of the package
that binds the name, a definition, an import (not in a function of it) or a `from .tills import *`,
and where none does at the file beside it that is called so.
Where several can be the last, as of a name that `try` and `except ImportError` both import, each is
named and none is proven, and so is one that an `import *` of a library further down may bring again
([the rule](../analysis/README.md)). A renamed name of a library leads nowhere, whatever is called
so here. An annotation leads to what the module has in the end, as a type checker reads it, and a
base to what stands above it. `from ...tills` leads nowhere where that is above the workspace. An
`import *` brings what a plain `__all__` lists, and may bring any name where that is put together.

`hover`, `references`, `implementation`, `prepareCallHierarchy`, `ulsp/impact` and `rename` mean the
same definition at a name in an import statement, and where only an alias has it, as `definition`
does. They say nothing of a whole module. A rename from an alias (`Base`) is refused, for it is a
name of that file alone; so is one of a name that an import may bring in place of the definition
(`try: from fast import run`, `except ImportError: def run()`).

**Type parameters** (`T` of `class Box<T>`, TypeScript and TSX) are locals: jump, highlight,
references, rename.

**Completion behind `.`, `->`, `::`, `?.`, `&.`** offers the members of the receiver's
type: what Tier 3 infers, what a declaration spells, the class around `self` or `this`,
or the type, module or package the receiver names. The statement is half typed, so it
is read with a name put at the cursor. The type's own members come first, then those of
each base; the detail has the signature and the type that declares it. Private ones
only inside the class, and never what makes an instance (`constructor`). When the receiver's type is not known the list is empty: no
keywords, no guesses.

**A rename while documents are not saved** writes what was typed too, or refuses and says where it
stands. An override, an implementation, the body of a declared C++ function, an overload signature of
TypeScript, a constructor called as its type: each definition that only an editor has is renamed with
the others where its own text and the types around it prove that it belongs to them
(`engine/src/lsp/typed_kin.hpp`), and named in a refusal where they leave it open, as a Go method that
may satisfy an interface. A method may have no class with a name around it, that of `const o: Shape = {
area() {} }`, of an anonymous class, of the body of an enum's constant: it goes by the type that the
object is written for, and is asked about where the text names none. So is a use on a value that may
hold the module of a function, `(await import('./a')).run()` or `m.run()` of a parameter in Python
(`engine/src/lsp/may_mean.hpp`): what is not proven to be another's is a question in a saved file, and
one in a buffer too. What proves it is what the text means: a C function is the one that a header
declares where the file includes that header, by the path and not by its last name; the method of a Rust
`impl` is of the trait that its path leads to. It is the same from whichever of them the rename is
asked: from the body that was typed the header goes along, and where a type is opened again (`class
Till` in a second file of Ruby, a `partial` of C#) each stops the rename of the other. A method that was
typed a moment ago is renamed as any other, from its definition or from a use. A definition that the
open text no longer has, or has by another name, is not left behind while its uses are written: that is
refused.

A parameter is renamed with the calls that name it, in the buffers and in the files, by whatever name
the function has there: `from .m import area as ar` in a package makes each `ar(w=2)` a call of it.
Ruby's `area(w:)`, which hands on the variable of that name, becomes `area(width: w)`.

Rename never guesses: a target reached only through a candidate edge, a target
with several equally proven definitions, a reference the resolver did not prove,
a site whose text is no longer the old name, a place asked at that would stay as it is (one of the two
in `lib.open() + open()`, the key of `{ open: 1 }`, a word in a comment or a string), or a use of the name no edge explains
([mcp.md](mcp.md#what-a-zero-says), open buffers read instead of the disk) makes it
refuse with the sites listed and nothing changed; so does a use by an accessor of another language
(Java's `getSize()` of Kotlin's `size`), or by a framework's rule (`belongs_to :customer`), and a new name
that makes something else of the definition (`type` in Rust, `__len__`, Go's `open` where another package
uses `Open`) or that something else has, where one of the two would hide the other: a definition in the
same scope, a type above or below, or the package, and an overload that takes as many arguments, for a
call may run that one then; and what the new name means where the old one is used, the `sum` of
`def go(sum): return total() + sum`. In a buffer both are told by its text. The MCP `rename` tool shares both
(`engine/index/reference_sites`, `engine/index/name_uses`) and adds `allow_heuristic` and
`keep`; the LSP has no such switch. What is renamed with a type, from the type or from one
of its constructors, is the same in both, and so is what makes several definitions one
symbol: those in one scope are renamed together, one that another file may add refuses
([mcp.md](mcp.md#writes-that-cannot-be-proven)). A method is renamed with what it overrides and
what overrides it. Here the two differ in one thing: a base that is not indexed stops an editor's
rename only where the method says that it overrides one (`override`, `@Override`, a Rust `impl` of a
trait). A base that only may declare it stops the MCP tool alone, which can be told to go on: in an
editor no method of a class with a framework's base could be renamed. `prepareRename` refuses what no new
name would pass: such an override, `mod title;`, a word of a sentence. What is found with the references
or hangs on the new name, `rename` alone says. What a rename leaves where the name may mean the same is
in a `window/showMessage`: the strings that spell it (`getattr(till, 'load')`), the members of a value that
is taken to have another, the files that were not read.

### Extensions

The same engine calls as the MCP tools ([mcp.md](mcp.md)), for agents that speak
LSP only. Listed under `capabilities.experimental.ulsp.methods`.

| Method         | Params                                                                                                                   | Result                                                                                                                                                                                                                                                                                                                                                     |
| -------------- | ------------------------------------------------------------------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `ulsp/settle`  | `{timeoutMs?}` (8000)                                                                                                    | `{settled, folders:[{uri, finished, changed?, epoch?, waitingFor?, pending?, problem?}]}`; a folder that did not finish says what it waited for and, once the disk was read, how many changed files are not in `epoch`                                                                                                                                     |
| `ulsp/impact`  | `{textDocument, position}` \| `{symbol}` \| `{diff}`, `depth?` (3), `limit?` (200), `allowHeuristic?` (false), `folder?` | `{seeds, items:[{name, kind, uri, line, depth, via, heuristic}], files, tests, testsKnown, possibleTests:[{path, lines, why}], testFilesUnread, testFilesOverLimit, testWalkCut, testNamesNotChecked, notIndexed, takenWhole, cut, gone:[{name, kind, uri, line, certain, uses:[{uri, line}]}], goneUnread, goneCut, total, truncated, deeper, uncertain}` |
| `ulsp/explore` | `{query, maxFiles?, budgetChars?, folder?}`                                                                              | `{status, text}` — the `explore` answer text (ADR 0012)                                                                                                                                                                                                                                                                                                    |
| `ulsp/status`  | `{}`                                                                                                                     | `{positionEncoding, folders:[{uri, root, state, problem?, epoch?, files?, symbols?, pending?}], documents:[{uri, version, language, tier}], text}`; `text` is the process and every workspace in full, as `ulsp daemon status` has them                                                                                                                    |

A field marked `?` in a result is left out when there is nothing to say: a folder that has no
index yet has no `epoch`, `files` or `symbols`. `timeoutMs` is for all the folders together.

`tests` of `ulsp/impact` empty is "none found", never "none": `testsKnown` (`proven`, `possible`,
`unknown`, `none_indexed`) says what it is worth, as `tests_known` of
[`--json`](cli-json.md#impact) does. `takenWhole` names the files that do not have the lines of `diff`,
as they were indexed: every definition of them is taken as changed. `cut` names those at which it has
fewer lines than its header counts, `gone` what it renames or deletes, with where code still writes the
name. `goneUnread` counts the files of `diff` that there was no time to read for that, and `goneCut` is
true where the time ended before every file was asked who writes those names.

`testFilesOverLimit` names workspace-relative test candidates over 4 MiB that do not name the change, and
were not searched to their end or name what depends on it. A test with `why: "bounded_prefix"` has a
name match in the bytes read, not a proven dependency. It has a path and no indexed line numbers.

`ulsp/impact` and `ulsp/explore` answer from one folder: `folder` (its URI), else the first. A
`textDocument` names its own. What another folder lacks takes nothing from the answer.

`ulsp/impact` lines are 0-based and encoding-free (no columns). `ulsp/explore` while no index is
ready answers `ContentModified` with the fix; `ulsp/impact` needs a
[complete one](#while-the-index-is-not-complete).

## Capabilities per language tier

A language claims only what its tier answers ([ADR 0005](../architecture/decisions/0005-language-tiers-deep-and-breadth.md),
spec §6.1). The table is published under `capabilities.experimental.ulsp.languages`;
a method on a document whose language cannot answer it answers `null`. The tier is the one
`ulsp status` and [languages.md](../plugins/languages.md) give (`indexer::declared_tier`).

| Tier        | Methods                                                                                                                                            | A language is at it when          |
| ----------- | -------------------------------------------------------------------------------------------------------------------------------------------------- | --------------------------------- |
| `syntax`    | documentSymbol, foldingRange, selectionRange, semanticTokens, syntax diagnostics, completion; the L3, L4 and L5 methods above by name (candidates) | it has a grammar and a tags query |
| `structure` | all of these, by lexical scope and import                                                                                                          | its plugin has a `locals` query   |
| `semantics` | `structure` plus typed hover, inlay hints, and arity and unknown-member diagnostics                                                                | its plugin has `types` rules      |

`inlayHint`, arity and unknown-member diagnostics answer only where Tier 3 rules know a type
(`engine/src/lsp/types.cpp`, `engine/src/lsp/diagnostics.cpp`). Not served, and
not advertised: `codeAction`, `formatting`, `linkedEditingRange`, `workspace/diagnostic`,
`completionItem/resolve` (an item is whole as it is sent).

## Editor setup

Every client spawns the same command: `ulsp serve --lsp`. Editors and agents on one
machine share one daemon, and one index per workspace root; add `--no-daemon` in CI
or a sandbox.

### Neovim (0.11+)

```lua
vim.lsp.config('ulsp', {
  cmd = { 'ulsp', 'serve', '--lsp' },
  filetypes = { 'c', 'cpp', 'go', 'java', 'javascript', 'lua', 'python', 'ruby', 'rust',
                'typescript', 'typescriptreact', 'json', 'sh', 'markdown' },
  root_markers = { '.git' },
})
vim.lsp.enable('ulsp')
```

Neovim 0.10: `vim.lsp.start({ name = 'ulsp', cmd = { ... }, root_dir = vim.fs.root(0, '.git') })`
from a `FileType` autocmd. It offers utf-8 first, so no position conversion runs.

### VS Code

No marketplace extension yet; a minimal local one with `vscode-languageclient`:

```ts
// extension.ts
import { LanguageClient } from 'vscode-languageclient/node';
export function activate() {
  const client = new LanguageClient(
    'ulsp',
    'ulsp',
    { command: 'ulsp', args: ['serve', '--lsp'] },
    { documentSelector: [{ scheme: 'file' }] },
  );
  client.start();
}
```

with `"activationEvents": ["onStartupFinished"]` and `"main": "./out/extension.js"`
in its `package.json`. VS Code offers utf-16 only; the server converts.

### Helix

```toml
# ~/.config/helix/languages.toml
[language-server.ulsp]
command = "ulsp"
args = ["serve", "--lsp"]

[[language]]
name = "python"
language-servers = ["ulsp"]   # repeat per language; add "pylsp" etc. after it to combine
```

### Zed

Zed registers language servers through extensions. A dev extension
(`zed: install dev extension`) with:

```toml
# extension.toml
id = "ulsp"
name = "ulsp"
version = "0.0.1"
schema_version = 1

[language_servers.ulsp]
name = "ulsp"
languages = ["Python", "TypeScript", "TSX", "JavaScript", "Rust", "Go", "C", "C++", "Ruby", "Lua", "Java"]
```

and a `language_server_command` returning `ulsp` with
`["serve", "--lsp"]`. Then in `settings.json`:
`"languages": { "Python": { "language_servers": ["ulsp", "..."] } }`.

## Tests

`tests/engine/lsp/`: `engine_lsp_positions_test` (the position table through real
requests, all three encodings), `engine_lsp_replay_test` (recorded VS Code, Neovim
and Helix sessions in `sessions/*.jsonl`), `engine_lsp_incremental_test` (random
edit streams vs a fresh open), `engine_lsp_cancel_test`, `engine_lsp_multiroot_test`,
`engine_lsp_navigation_test`, `engine_lsp_syntax_test`, and `engine_lsp_latency_test`
(label `integration`: hover p99 while this repository indexes on every core).
