# Changelog

Notable changes to the **engine** (`ulsp`). graph-lite is versioned and released
independently; its changes are in [graph-lite/CHANGELOG.md](graph-lite/CHANGELOG.md),
because an embedder tracking the library should not have to read engine entries
to find them.

Each release section below is written by the release PR from the conventional
commit subjects merged since the previous release; do not edit one by hand
([releasing.md](docs/engine/releasing.md)).
Versioning: [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [1.6.1](https://github.com/developerz-ai/universal-lsp/compare/v1.6.0...v1.6.1) (2027-01-01)


### Bug Fixes

* Keep incremental facts equal to rebuilds ([#569](https://github.com/developerz-ai/universal-lsp/issues/569)) ([d2af171](https://github.com/developerz-ai/universal-lsp/commit/d2af1713b0fc378c3bba61d2a1c90fd4af863c6e))
* Prevent silent rename and delete damage ([#568](https://github.com/developerz-ai/universal-lsp/issues/568)) ([3de04ea](https://github.com/developerz-ai/universal-lsp/commit/3de04ea90ce778e61498e81ccdaf3e313f8109fd))
* Restore the repository gate on fleet boxes ([#561](https://github.com/developerz-ai/universal-lsp/issues/561)) ([995471a](https://github.com/developerz-ai/universal-lsp/commit/995471a59a01ff06b947660d546eccaaa4acf351))
* **rust:** keep child modules below deep plain mounts ([#567](https://github.com/developerz-ai/universal-lsp/issues/567)) ([1abeb8b](https://github.com/developerz-ai/universal-lsp/commit/1abeb8b09bc23ea8ce842942542ba51e720bd087))
* Validate targets before symbol writes ([#570](https://github.com/developerz-ai/universal-lsp/issues/570)) ([098c54c](https://github.com/developerz-ai/universal-lsp/commit/098c54c76a35aba9e5ba5105b73004be71fd2e9f))

## [1.6.0](https://github.com/developerz-ai/universal-lsp/compare/v1.5.2...v1.6.0) (2026-12-30)


### Features

* **python:** `self` has its type in a property, in a class method and under any decorator, and what returns `self` gives the object it was called on ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** an attribute, a module's variable and what a function gives keep their class across files: 35,000 more uses are certain in Django, Celery, FastAPI, REST framework and Spark; a first index of a Python project takes 4 to 6 % longer for it than with 1.5.2 ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** go to definition, hover, references and rename follow a package's `from .x import *` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **ruby:** `create(:till)` is tied to `factory :till` and gives a `Till`, for FactoryBot and Fabrication, and `affected` goes from a factory to the specs that ask for it ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** `z.iso.date()` is certain where a module hands on another by a name (`export * as iso from "./iso"`) ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** 150,000 more uses are certain in VS Code, Excalidraw, Zod and Hono: types written in place, imports taken apart, what an imported function made, functions with several returns ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))


### Bug Fixes

* `affected` no longer names a `conftest.py` or a spec's helper as a program that no runner is given ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a decorator `admin.action` is the `action` of `admin`, and `register.filter` a use of the method, in Python and TypeScript ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a method no longer hides one that its class inherits for other arguments, in Java, Kotlin, C# and C++, and a rename asks of such a call where it left it behind in silence ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a method that a class does not have is no longer certainly that of another module's class of the name (Go, Swift, C++, TypeScript, Python) ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename is no longer refused for the base of another class with the same name ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename no longer writes a member of another type with the same name, from another file or a library, and `log()` beside `logger.log()` is no question any more ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename no longer writes a place that is not proven because another one in the same function is, `other().open()` beside `till().open()`, and callers list such a line as uncertain ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename no longer writes into the import of another file that is called the same, `./b/mod` beside `./a/mod` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename no longer writes the import of another symbol of the same name, and such an import is no longer listed as a use ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename of a method `size()` no longer writes the field in `this.size`, which in Java, Kotlin and PHP is never the method ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a thread of the published Linux binary has 1 MiB of stack, not musl's 128 KiB, less than a walk over nested code may take ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a value that is handed on keeps its type, and so does what it is handed to ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **build:** the engine compiles with GCC 13 again, and the thread check runs ([#559](https://github.com/developerz-ai/universal-lsp/issues/559)) ([9dccc7a](https://github.com/developerz-ai/universal-lsp/commit/9dccc7a0dc421e6ca6da71833e1d880dac71f222))
* **cpp:** a rename of a class writes the constructors that initialize it, `Square() : Shape(1) {}` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **daemon:** a workspace whose directory is gone no longer has its status published ten times a second ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* each module of a list is an import under its own name in Lua (`local a, b = require("a"), require("b")`), SCSS and PowerShell ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* Haskell's `hiding (f)` takes no `f`, Solidity's `{C as K}` binds `K`, and a type that Kotlin or Scala imports under another name is that type ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **java:** `till::open`, a method named behind a value, is a use of it, and a rename writes it ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **javascript:** `export { make as default }` and `export { default } from "./store.js"` hand on a default, and `export default new Api()` an object: calls through them led nowhere, or to a guess ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **java:** what a record's accessor gives has its type, so `line.start().x()` is certain ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **kotlin:** `with(till) { open() }` is a call of the till's ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **lsp:** a rename asked at a library's name no longer renames the method of that name here ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **lsp:** completions behind what gives `this` or `self` are the members of the object ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **lsp:** rename, references and go to definition read an unsaved text as it stands: an import that was changed in it, a call that was added ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **lua:** a rename of `function M.open()` writes the `M.open()` in its own file, and so does that of JavaScript's `exports.open = () => {}` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **npm:** a copy that npx got while npm did not serve its binary yet heals at the next start, where it failed until the next version ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** `y = self.make()` and then `y = Store()` no longer prove that every other `self.make().run()` is `Store.run` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** a file of a package that is called like a module of the standard library, `utils/json.py`, is no longer taken for it ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** a function's own import goes before a definition of the module with that name ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** a name that an import binds and something else in the module too is no longer proven to be the import's, nor is one that an `import *` further down may bind again ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** an `__all__` that is changed further down (`del __all__[0]`, `extend` in an expression) no longer proves which names a star brings ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** an annotation between an import and a class of the same name is a guess, for Python 3.13 and 3.14 read it apart, unless `from __future__ import annotations` settles it ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** an import of the project's own package is found where that stands in a folder, as Spark's in `python/`, and where a project lies inside the project, as `examples/tutorial` in Flask ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** the last statement that binds a name decides what it is, across `import *`, `try` and `except ImportError`, a package's files and modules that import each other ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** what `__init__` gives an object is no longer taken for an attribute of its class ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** who asked for the base of a class asks again when an import is moved past it ([#555](https://github.com/developerz-ai/universal-lsp/issues/555)) ([a4d01e2](https://github.com/developerz-ai/universal-lsp/commit/a4d01e20e519cf1a7a9f82899eebd9a82621fbdf))
* **ruby:** a rename of what `attr_accessor` declares writes `order.status = 1` too ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **rust:** `<Till as Open>::open` is the trait's ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **rust:** a function that calls the workspace's own `debug!` or `trace!` keeps its names certain ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **rust:** a name under an `#[cfg]` no longer hides what other builds mean by it, and an `extern crate kit as dep;` is followed from every module ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **swift:** a method no longer hides one of the same labels that its class inherits or that an extension in another file adds ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **swift:** a rename reads the labels of a call: `till.open(by: 1)` is none of `open(with:)` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** `declare const window` at the top of a script is that window, and not the browser's ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** `new Api()` beside a function's own `interface Api {}` makes the imported class ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** `Till.open()` is the class's own `open` and `till.open()` that of an object, where a class has one of the name on each side ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** `y = this.make()` and then `y = new Store()` no longer prove that every other `this.make().run()` is `Store.run`, in JavaScript and Lua too ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** a field keeps its written type where it is declared below the constructor that sets it, and a name with a written type keeps that in a list and behind a parameter ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** a name that a module exports itself is no longer taken from its `export * from` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** a rename of a type asks about what `declare module './till' { interface Till { .. } }` adds to it ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** a type parameter no longer takes the type of a value that stands beside it, `Box<Other>.held` in a file with a `new Store()` ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** an interface no longer has the methods of a constant with its name ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** assigning to an inherited member no longer changes what the member is taken to be in that file ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** what `return this` gives is the object it was called on, across files too, where the base's method was proven ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **typescript:** what a module keeps to itself no longer hides what its `export * from` hands on, and a rename stops where a module hands a name on under one of its own ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **update:** an automatic update that failed is tried again an hour later, not a day ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))


### Performance

* a file of generated code with thousands of guesses, or of one name's definitions, is judged in one pass ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename goes through a file once, and no longer once for each place in it ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* a rename of a method that thousands override, and `map` of what is unused, no longer grow with the square: 4,000 classes took 9 s and 1.3 GB ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* in a file with thousands of calls of an imported function each is proven in time, and a rename is no longer refused there ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))
* **python:** a new file or a changed import has only those files resolved again that asked for it: in Django one, where `from django.db import models` in a new file took 888 ([8578a34](https://github.com/developerz-ai/universal-lsp/commit/8578a34f884b8eaeed0aecee1fef6ab12e18d9e1))

## [1.5.2](https://github.com/developerz-ai/universal-lsp/compare/v1.5.1...v1.5.2) (2026-12-29)


### Bug Fixes

* a `global` outside every function in PHP or Python no longer ends the editor session ([74ba26b](https://github.com/developerz-ai/universal-lsp/commit/74ba26b323168aad6f95980ea7cc91542fc9d9da))
* **analysis:** a half-typed Java file no longer ends the index ([74ba26b](https://github.com/developerz-ai/universal-lsp/commit/74ba26b323168aad6f95980ea7cc91542fc9d9da))

## [1.5.1](https://github.com/developerz-ai/universal-lsp/compare/v1.5.0...v1.5.1) (2026-12-28)


### Bug Fixes

* a project that this user may not read is answered with that, not with "there is no file here" ([e59e185](https://github.com/developerz-ai/universal-lsp/commit/e59e1855d76254e3f2311852c4bf14de4b156119))
* **graph-lite:** a project that vendors the library with `add_subdirectory` links; what to compile it with is named in `GRAPH_LITE_PRIVATE_LIBRARIES` ([75fddd6](https://github.com/developerz-ai/universal-lsp/commit/75fddd6f2d2dead0146f19f21b4305125d8fc139))
* **graph-lite:** the release archive holds all that its build needs: up to 0.2.6 CMake refused it ([75fddd6](https://github.com/developerz-ai/universal-lsp/commit/75fddd6f2d2dead0146f19f21b4305125d8fc139))
* **release:** match changelog versions literally ([#539](https://github.com/developerz-ai/universal-lsp/issues/539)) ([6959a99](https://github.com/developerz-ai/universal-lsp/commit/6959a990400254ce2c660de675a4f2432be07521))
* **typescript:** a `null` in a package's `exports` is read as Node reads it, in a list and under a condition of the project's own ([#528](https://github.com/developerz-ai/universal-lsp/issues/528)) ([e59e185](https://github.com/developerz-ai/universal-lsp/commit/e59e1855d76254e3f2311852c4bf14de4b156119))
* **update:** on Windows an automatic update no longer gives up for a day when another program has ulsp open, and says what it gives up for ([#527](https://github.com/developerz-ai/universal-lsp/issues/527)) ([e59e185](https://github.com/developerz-ai/universal-lsp/commit/e59e1855d76254e3f2311852c4bf14de4b156119))

## [1.5.0](https://github.com/developerz-ai/universal-lsp/compare/v1.4.0...v1.5.0) (2026-12-28)


### Features

* **affected:** says when its list is most of the test files, and `impact` how to get every test that may run a change ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **explore:** what holds for a whole list is said once, and more code is shown in the room that leaves ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* Java, Kotlin and Swift: a call on a value of a type written by its path (`Outer.Inner`, `p1.Base`) is proven ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **python:** `self.x = v` in a class that has a base is found, with who reads and writes it, over jump, references, impact and rename ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **python:** a keyword given to a class, `Till(limit=3)`, leads to the parameter of the `__init__` it runs, a base's too ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **python:** a type alias in an annotation, and a name in a string annotation (`-> "Square"`), are uses of what they name ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **sync:** `--json` has `resolved`, the number of files looked up again ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))


### Bug Fixes

* `Api.load()` finds the static field that holds the function, in TypeScript, JavaScript, C# and Python ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* a file dated past the year 2262 no longer overflows the time that ulsp compares ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **affected:** a function's own test no longer hides that a queue, a registry or a setting starts it too ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **affected:** finds the tests that run a JSX runtime, and those that render a Django template tag ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* an edit or a pull keeps what the index saved, whatever a file quotes: one edit in rails takes 7% of a first index, not 21% ([#517](https://github.com/developerz-ai/universal-lsp/issues/517)) ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **analysis:** `import a, b` in Python and `const a = require("./a"), b = require("./b")` in JavaScript bind each name to its own module, where `b.f()` was proven to be `a.f` ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **daemon:** a repository that is deleted and put back at the same path is found again on Linux, and `ulsp status` says when its directory is not there ([#519](https://github.com/developerz-ai/universal-lsp/issues/519)) ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **daemon:** saving a large source file while it is read no longer ends the daemon that serves every session ([#518](https://github.com/developerz-ai/universal-lsp/issues/518)) ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **daemon:** the log says how long an index took and how large it is, and no longer warns about each client that leaves ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **docker:** the image runs as any user, not only root ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **engine:** Prevent overflow in POSIX cache root birth times ([#525](https://github.com/developerz-ai/universal-lsp/issues/525)) ([aaba924](https://github.com/developerz-ai/universal-lsp/commit/aaba9241a81f692b97b397c12b6e9ef3deabc4b0))
* **install:** the text for agents asks for the tests over MCP, and names no command that an npx or container user has not got ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* Java, Kotlin, C#, Swift: a type's name means what it means in the class that writes it, so a call no longer goes for certain to another class of that name ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **python:** a jump from an import goes to the module or the name it imports, not to another definition of that name ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **ruby:** renaming an instance variable in an editor is refused; it wrote the new name without its @ ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* Swift, Java: a type parameter is no longer taken for a class of its name (`func run<T: Port>(s: T)`, `init<T>`, a generic constructor) ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **typescript:** a function or class declared in one callback (`describe(() => { function make() {} })`) is no longer taken for the imported one, or for that of another callback, in JavaScript too ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **typescript:** an import through a package's own `exports` condition (`customConditions`, `"@acme/source": "./src/index.ts"`) or a `./*` pattern finds the source file: about 10,000 more uses are certain in excalidraw, and as many in zod ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **watch:** on Windows `settle` no longer returns before the last save is in the index ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))


### Performance

* `explore` and `relations` no longer go through all paths and languages of the project for each question ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* a C# file with an expression of thousands of terms, as generators write them, no longer takes seconds to read ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* a pull of half of rails takes 9% fewer instructions ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* a version that changes in a package.json, composer.json, tsconfig.json or compile_commands.json no longer resolves the whole project again ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **affected:** leaves out tests that cannot reach a class: 28 of 40 files on rack where it listed all 40, still none missing ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* **explore:** a tenth faster at the median, 6.5 ms where it took 7.4: the disk is asked about each file once an answer, with a third fewer system calls on django and tokio ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* reading a project's files, the largest part of a first index, takes 5 to 20% fewer instructions (Django 9%, Rails 16%, Hono and OkHttp 20%) ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))
* the first index of a project of more than 256 files needs 13 to 17% less memory at its peak (Rails 372 MiB to 323 MiB) ([fe08118](https://github.com/developerz-ai/universal-lsp/commit/fe08118e826be222b59788f3698b952110a7daa4))

## [1.4.0](https://github.com/developerz-ai/universal-lsp/compare/v1.3.0...v1.4.0) (2026-12-28)


### Features

* **affected:** `--json` has `by_association`, the classes that `--sure` did not follow ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **cpp:** operators, conversions and destructors in a class are found, and own what they call ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* go to definition from `new C()` gives the class and its constructor ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **kotlin:** extensions, companions and source sets are followed further, and an extension on a library's type is listed as the only one of its name, not as proven ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* Laravel's `dispatch` and Celery's class tasks reach the method they run ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* operators of C#, Dart, Swift, Scala, Haskell, Elixir and Julia are definitions ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **ruby:** `delegate` and `def_delegators` define methods that call their target, and `belongs_to` and `has_one` type the calls in a model ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **ruby:** enqueuing a job is a call of its `perform`, and calls of mailer actions are proven ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **rust:** code under `#[cfg]` has proven callers ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* search, symbol and explore take `operator[]`, `~Till` and `operator bool` as typed ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **swift:** a target is where its `Package.swift` says ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **typescript:** a default import is certain when its module names what it exports, and an import leads to its file ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **typescript:** type parameters are found, highlighted and renamed ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))


### Bug Fixes

* a failed save leaves no files behind, and a filesystem without locks is reported ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* a name that is not there is not answered with another one, in scripts other than Latin and among operators ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* a search that was cut short names the files it left only when they are few, and a name not found says when files are still being read ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **affected:** `--sure` no longer ties a Rails model to every test that names a model associated with it ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* an index survives a reboot on btrfs or NFS, and a read-only cache can be asked ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **daemon:** saves its index again when the cache was deleted, and tries again by itself when a save fails ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **engine:** keep OneChange seeds within the CPU budget ([#513](https://github.com/developerz-ai/universal-lsp/issues/513)) ([cce15b2](https://github.com/developerz-ai/universal-lsp/commit/cce15b2881f8e21eaf188dcb5b26e407c1d375ca))
* **explore:** shows the source it read when its time runs out ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **init:** `init` and `sync` write their marker on NFS where the server reports its ACLs ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **lsp:** a jump from a name imported from outside the workspace goes to no unrelated definition of that name ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **map:** an unused `getSize()` of TypeScript is listed, though something else has an `x.size` ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **mcp:** explore and search keep their options in the call they offer after settle ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* no operator or destructor is called unused, and renaming one is refused ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* Recheck PR [#476](https://github.com/developerz-ai/universal-lsp/issues/476) Sidekiq eval grading findings ([#501](https://github.com/developerz-ai/universal-lsp/issues/501)) ([2fb5ba0](https://github.com/developerz-ai/universal-lsp/commit/2fb5ba006a977c42c11ed5d69664d11817edb395))
* **rename:** stops where another word runs or names the method ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* Restore the Linux fleet gate ([#511](https://github.com/developerz-ai/universal-lsp/issues/511)) ([599ef50](https://github.com/developerz-ai/universal-lsp/commit/599ef50c6d26eb56aac286f55167aa4731851b01))
* **ruby:** a class built on another library's `ApplicationRecord` is not taken for a Rails model, and completion offers a protected method only where it can be called ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* Select the pinned Bun before fleet setup ([#512](https://github.com/developerz-ai/universal-lsp/issues/512)) ([857858e](https://github.com/developerz-ai/universal-lsp/commit/857858e4229a741916767269054c971527d60a14))
* **typescript:** `import Host from "bun"` of a `declare module` is no longer certain to be what is called `Host` there, and a jump goes to its default export ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **typescript:** types behind a generic call signature are found ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **windows:** a file name that is not valid text no longer stops indexing ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))


### Performance

* **explore:** a first answer takes about half the time; names in comments are told from the index ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* many small saves no longer leave a file each ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))
* **map:** what nothing uses is searched for on all cores, in less than half the time ([afb2cf1](https://github.com/developerz-ai/universal-lsp/commit/afb2cf1c66bd49b963f1cb29651cd6a6dc2683db))


### Documentation

* **engine:** measure memory with several projects open and the answers before CodeGraph's first ([#502](https://github.com/developerz-ai/universal-lsp/issues/502)) ([a31e869](https://github.com/developerz-ai/universal-lsp/commit/a31e869b863efc3009fce42bcd9c39065b8c2273))
* **engine:** publish ulsp and CodeGraph timed from no index to the first answer ([#490](https://github.com/developerz-ai/universal-lsp/issues/490)) ([7d50df7](https://github.com/developerz-ai/universal-lsp/commit/7d50df738415bea553014ddebc7dff0eaaa326eb))
* **engine:** say how long one answer took on Gin once ulsp had its index ([#508](https://github.com/developerz-ai/universal-lsp/issues/508)) ([d5efbd2](https://github.com/developerz-ai/universal-lsp/commit/d5efbd2d2818416ea00ec936ae7546ec199de0a7))

## [1.3.0](https://github.com/developerz-ai/universal-lsp/compare/v1.2.0...v1.3.0) (2026-12-26)


### Features

* a class or module that several files open is one symbol, with every place in the answer ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* add a hand-run ulsp-vs-grep Ruby agent benchmark ([#476](https://github.com/developerz-ai/universal-lsp/issues/476)) ([4f16d00](https://github.com/developerz-ai/universal-lsp/commit/4f16d00349de829e897c81ecf6a0c2ee6a788420))
* **affected:** `[affected] outside` says which tests start the program, and a test is tied to the script it runs ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **affected:** C that Swift, Lua, Python or another language uses by its name leads to their tests ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* an agent's session goes on when its daemon is updated, restarted or killed ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* an answer says `partial` while files are still being read, and the first ones have the file that defines what is asked about ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **cli:** `init` and `sync` name what they could read only in part ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **cli:** a mistyped name gets the nearest ones, a word other tools use gets the command that does it ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **cpp:** GoogleTest, Catch2, doctest and Boost fixtures are tied to their tests ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **elixir:** struct fields and behaviour callbacks have their uses ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **explore:** an exact name leads the answer, and `[index] rank_lower` puts what you name below the rest ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* files up to 4 MiB are read, one large one at a time ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* index Objective-C NS_ENUM families as enums with members ([#479](https://github.com/developerz-ai/universal-lsp/issues/479)) ([1c8b3cb](https://github.com/developerz-ai/universal-lsp/commit/1c8b3cb069c6aff13a2199e463a926642cc55a2a))
* **javascript:** files with the types of Flow are read with the TSX grammar ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **jvm:** Java and Kotlin files of one package see each other, accessors included ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **lsp:** the editor shows what is wrong with a folder ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **objc:** enums made by Apple's macros are enums ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* of the uses that nothing proves, the likeliest come first ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **python:** pytest fixtures are tied to the tests that take them ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* relations, impact and explore say whether their list of uses is whole, and list the tests of a change to the end ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **ruby:** constants by where the autoloader looks, Rails associations, RSpec groups, `private` and what a script defines ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **rust:** items and names inside macro calls are definitions and uses ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* the deb and rpm install shell completions, and the container takes a command ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **typescript:** types through destructuring, unions, aliases and object literals, and what overrides a member of one ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))


### Bug Fixes

* a home or system directory is no workspace unless it says so ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* a use names the lines that prove it, not those of another class or namespace beside them ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* a write of a property is a use of its setter, a read one of its getter ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* an override that a framework calls is not listed as unused ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **c,cpp:** a function pointer declared inside an `#if` is a definition ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **c:** a call of a library function is no proof of the function of that name here, and vendored inline functions have their callers ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **cpp:** classes and fields behind macros keep their names, and an object that takes arguments is no function ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **csharp:** a type of a project that nobody references has no uses in another, and a `file` type is its file's ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **daemon:** under a service manager no client can make it restart in a loop ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **edit_symbol:** a delete takes the decorators of its definition along and nothing else of the line ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **elixir,erlang:** `get/1` and `get/2` are two functions, and a call is of the one that takes its arguments ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **export:** every line of `export --jsonl` is UTF-8, whatever bytes a name has ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **go:** `const A, B = 1, 2` defines both ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **go:** what one module of a repository uses of another is found, and a value in `new` is no parse error ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **install:** a config is never missing or cut, whenever the installer is killed; a Codex config with inline tables stays valid ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **install:** a table of the user's below ulsp's in a Codex config stops no install ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **java,kotlin,csharp:** a method that cannot take the call, or that it cannot see, hides none that can ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **java,kotlin:** a class that no import names is no certain target ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **kotlin:** receivers of lambdas and extensions, what is private to a file, and `expect` with its `actual` ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* macOS and Windows: a case-only rename leaves both names indexed ([#469](https://github.com/developerz-ai/universal-lsp/issues/469)) ([4657ce6](https://github.com/developerz-ai/universal-lsp/commit/4657ce6a07929b31ed78c14e8014c94cc3725c77))
* **macos,windows:** a rename that changes only the case of a letter leaves one name, and a replaced file of the same size and time is seen ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **python:** what is reached through a module that is not indexed is not taken for the file's own ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* Rank an explore file by its best match, not the sum of its matches ([#492](https://github.com/developerz-ai/universal-lsp/issues/492)) ([a5a227d](https://github.com/developerz-ai/universal-lsp/commit/a5a227d0326000f9948e70f4de93e6b4419f171d))
* **rename:** the whole family of overrides and the re-exports go along, or the answer names the base that stops it ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **ruby:** in a block that a gem runs on an object of its own, a bare call is a guess; what one gem's tests define is not another's ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **rust:** a file that is `use`d as a type no longer ends ulsp with a crash ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **rust:** index items passed through macros, offer candidates for unknown macros ([#483](https://github.com/developerz-ai/universal-lsp/issues/483)) ([0f96856](https://github.com/developerz-ai/universal-lsp/commit/0f968560deb7d6e6530e0f727ebddec824e118af))
* **scala:** a name means what its package and imports say, and a call is of the overload that takes it ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **shell:** a quote inside a comment or a here-document no longer hides the functions after it ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* stop ninja's load limit from starving builds ([#459](https://github.com/developerz-ai/universal-lsp/issues/459)) ([c5f5cca](https://github.com/developerz-ai/universal-lsp/commit/c5f5cca32c25e9480e291b8c32d67da6e8990d7f))
* strip C# XML tags from doc text in hover and search ([#463](https://github.com/developerz-ai/universal-lsp/issues/463)) ([8bdb3cf](https://github.com/developerz-ai/universal-lsp/commit/8bdb3cf8f6ec7e76aa843ff14a40344895736a63))
* **typescript:** `using x = ...` declares x, and what `declare module` adds is found ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))


### Performance

* `map` for what nothing refers to finishes on a repository with thousands of generated files ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* a scan for many names opens each file once ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* one changed file is taken in without reading the whole index ([#471](https://github.com/developerz-ai/universal-lsp/issues/471)) ([3d0878c](https://github.com/developerz-ai/universal-lsp/commit/3d0878cd9952d76201b96b61b2ca1302ae6db2a7))
* **python:** a test file asks for the fixtures of its own directories, not for all of the repository ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* **ruby:** Rails is indexed in a quarter of the time ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* the architecture view of `map` reads what is certain: 0.5 seconds on ASP.NET Core, not 7.6 ([854c7ed](https://github.com/developerz-ai/universal-lsp/commit/854c7eda1dbdbb65a296d7930e0e004be05c9aac))
* the first file of a language costs 15 ms, not up to half a second ([#468](https://github.com/developerz-ai/universal-lsp/issues/468)) ([97521a5](https://github.com/developerz-ai/universal-lsp/commit/97521a50f82726597f69d94c230ab6799ed5e669))


### Documentation

* `affected --json` stops where the plain list does, and what a release costs now ([#456](https://github.com/developerz-ai/universal-lsp/issues/456)) ([8dad4bf](https://github.com/developerz-ai/universal-lsp/commit/8dad4bf89c29f136d652fa66458bc70ec539b5a3))
* CLAUDE.md is half as long, and a push needs the scoped check ([#475](https://github.com/developerz-ai/universal-lsp/issues/475)) ([16ab99c](https://github.com/developerz-ai/universal-lsp/commit/16ab99cee7b7238ce389bbe36d8546a0a089f85e))

## [1.2.0](https://github.com/developerz-ai/universal-lsp/compare/v1.1.0...v1.2.0) (2026-12-25)


### Features

* ulsp works for everyone who opens a project, and says what it does not know ([#444](https://github.com/developerz-ai/universal-lsp/issues/444)) ([2ce8dec](https://github.com/developerz-ai/universal-lsp/commit/2ce8dece6fb47271f6a2fb5ab5c5a03293a0d19f))


### Bug Fixes

* `affected` lists only tests, names a proven reason first, and answers --json in half a second ([#450](https://github.com/developerz-ai/universal-lsp/issues/450)) ([880bace](https://github.com/developerz-ai/universal-lsp/commit/880bacef9841b93fa982b9f634164bbebcc6a207))
* on Windows a file that somebody reads is replaced a moment later, not never ([#454](https://github.com/developerz-ai/universal-lsp/issues/454)) ([8b4b11d](https://github.com/developerz-ai/universal-lsp/commit/8b4b11dfdfd3dba2655a120495c4f779c5599fe9))
* **plugins:** build the community plugins test under GCC 13 ([#455](https://github.com/developerz-ai/universal-lsp/issues/455)) ([6af38aa](https://github.com/developerz-ai/universal-lsp/commit/6af38aa75af7aba67da4f04cc5a7c9eb38892d21))

## [1.1.0](https://github.com/developerz-ai/universal-lsp/compare/v1.0.0...v1.1.0) (2026-12-25)


### Features

* ulsp keeps itself up to date ([#441](https://github.com/developerz-ai/universal-lsp/issues/441)) ([feef674](https://github.com/developerz-ai/universal-lsp/commit/feef6741bed712669702f26a2513aa18f01f5c62))


### Bug Fixes

* **release:** npm gets the main package once it serves the five parts ([#436](https://github.com/developerz-ai/universal-lsp/issues/436)) ([3e00f18](https://github.com/developerz-ai/universal-lsp/commit/3e00f18b29596b0fbaefd5b9688869e962b96fb8))

## [1.0.0](https://github.com/developerz-ai/universal-lsp/compare/v0.7.0...v1.0.0) (2026-12-24)


### ⚠ BREAKING CHANGES

* **cli:** `affected` exits 0 with every test file where nothing bounds the change, and says why on stderr. Exit 1 is left for what even that list may miss. A script that ran the whole suite on exit 1 of its own can drop that.
* **config:** `index.deprioritize` in `ulsp.toml` is refused. It had no effect: delete the line.
* **plugins:** `engine = ">=0.N"` is refused, write `engine = ">=1.0"`. The tables `scopes`, `test_markers`, `string_literals`, `imports.calls` and `imports.nodes`, `queries.textobjects`, and `grammar.path`, `.symbol` and `.abi` are gone: delete them. `ulsp plugin check <dir>` names each.
* **plugins:** symbol kinds mean the same in every language: `doc_section` is `section`, a struct, an enum and an interface are that everywhere, a Haskell type with constructors is an `enum` or a `struct`. Symbols whose kind or qualified name changed have new handles.
* **mcp:** MCP `rename` takes `allow_heuristic`, not `include_candidates`. `rename` and `edit_symbol` refuse while a use of the name is not proven. `symbol` takes `handle`, not `name`, and repeats source unless `dedup` is true. An unknown `kind` or `lang` and a number out of range are refused.
* **workspace:** files git tracks in `deps/`, `vendor/`, `build/`, `dist/`, `target/`, `generated/`, `external/` and `extern/` are indexed, and so are tracked files that `.gitignore` matches. An `[index] exclude` entry in `ulsp.toml` keeps one out.
* **cli:** a command or client below the root of a repository is about the whole repository, not about the directory it was started in.
* **cli:** `affected` and `impact` exit 1 for a path that is not indexed and 2 for `--diff` input that is no diff; both exited 0. A failed file or network operation of `update`, `install` and `plugin` is exit 4, not 1.
* **cli:** `--json` shapes: `languages.<id>.level` is `tier` (`syntax`, `structure`, `semantics`), a check of `doctor` has `status` and `fix` in place of `ok`, `path` has `paths[]` for every `--k`, `check-layers` has symbols in `from` and `to`, `truncated` of `impact` means the limit alone and `deeper` the depth. `relations` lists 50 edges each way unless `--limit` says more.
* **config:** `watch.quiet_ms` and `watch.max_wait_ms` in `ulsp.toml` are refused, write `quiet = "100ms"` and `max_wait = "500ms"`. `ULSP_DAEMON_IDLE_EXIT_MS`, `ULSP_WORKSPACE_GRACE_MS` and `ULSP_WORKSPACE_IDLE_MS` are refused: the names without `_MS` take a time with its unit, such as `30m`.
* **cache:** the cache of a workspace is at `<cache home>/ulsp/<hash>-<version>-f<format>/`. Read `cache_dir` in `.ulsp/index.json` or in `ulsp status --json`. The first use of 1.0 builds each index anew.

### Features

* a one-hour daemon soak, fair queueing per workspace, and the upgrade bug the soak found ([#400](https://github.com/developerz-ai/universal-lsp/issues/400)) ([86f0446](https://github.com/developerz-ai/universal-lsp/commit/86f04464a8beee119f0ac2011a4db744a56faa61))
* add ## Rows section to improve brief with existing check definitions ([#407](https://github.com/developerz-ai/universal-lsp/issues/407)) ([d6cb96a](https://github.com/developerz-ai/universal-lsp/commit/d6cb96a6096f34e1d9ff350425fc27863c250676))
* affected prints a list that is safe to run, overrides have edges, and nothing unproven is certain ([#418](https://github.com/developerz-ai/universal-lsp/issues/418)) ([de0f86b](https://github.com/developerz-ai/universal-lsp/commit/de0f86b92d9a0c5cace227366dec10a05d8d524c))
* **analysis:** constants, fields, properties, macros, enumerators and ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **analysis:** the calls of a constructor are the places that make one ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* answers that say what they do not know, and one contract for 1.0 ([#406](https://github.com/developerz-ai/universal-lsp/issues/406)) ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* batch 3 — C# compilation projects, Swift value-type writes, tests that count work, release-safe squash commits ([#399](https://github.com/developerz-ai/universal-lsp/issues/399)) ([55c3e33](https://github.com/developerz-ai/universal-lsp/commit/55c3e330ba061972e6974f628a46e7dfeb4b8b23))
* **cache:** every version of ulsp has a cache directory of its own ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **cli:** a command or client below the root is about the repository ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **cli:** a long index says on a terminal how far it is, and doctor ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **cli:** affected prints a list that is safe to run, or every test ([de0f86b](https://github.com/developerz-ai/universal-lsp/commit/de0f86b92d9a0c5cace227366dec10a05d8d524c))
* **cli:** one table of commands, and `--json` shapes that hold for 1.x ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **config:** times and sizes carry their unit ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **cpp:** macros in front of a declaration and around a call, access of ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **csharp:** global usings and projects decide what a name can mean ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **extract:** the comment above a definition is its documentation, in ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **java,kotlin:** a test sees the sources of its package, whatever the ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **javascript:** values are typed by how they are made and by JSDoc ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **lsp:** completion behind a member operator offers the members of the ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **lsp:** definition, references, highlight, hover and rename of a ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **lsp:** initialize is answered before the folders are open, and a ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **mcp:** a zero is checked against the text of the code: an answer ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **mcp:** rename and edit_symbol refuse while they know of a use they ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **plugins:** a manifest is for one major version and says which keys ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **plugins:** one closed vocabulary of symbol kinds, the same in every ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **rust:** names resolve across crates, read from Cargo.toml ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **search:** a question is ranked by how much of it a definition ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **workspace:** what git tracks is indexed, whatever its directory is ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))


### Bug Fixes

* **analysis:** a saved file leaves the same graph as a fresh index ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* batch 4 — macOS indexes at full disk speed; 5 GB dev trees, cached and sharded CI ([#403](https://github.com/developerz-ai/universal-lsp/issues/403)) ([44f4098](https://github.com/developerz-ai/universal-lsp/commit/44f409892ae8c4a7e20d47e8a3a277a02d4ec58f))
* **ci:** a later push trusts only a run its own planner planned, and builds for a binding ([#412](https://github.com/developerz-ai/universal-lsp/issues/412)) ([4b3d4ad](https://github.com/developerz-ai/universal-lsp/commit/4b3d4ad8fd685cef23b7985162f596af156cc9b3))
* **cli:** affected and impact never answer bad input with an empty ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **config:** a setting that did nothing is refused ([de0f86b](https://github.com/developerz-ai/universal-lsp/commit/de0f86b92d9a0c5cace227366dec10a05d8d524c))
* **daemon:** a full disk, a dead disk or an editor that leaves stops no ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **index:** after a restart, a save that only moves text loses no ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **install:** wget2 stays on https, and a wget that hides where it was ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* reject discarded macro arguments as injected-class evidence ([#416](https://github.com/developerz-ai/universal-lsp/issues/416)) ([656af84](https://github.com/developerz-ai/universal-lsp/commit/656af840aa3fbfb47aa4cc8a32c8e0687b86f7b3))
* **security:** parsing, facts, types, names and uses have work and time ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **update:** a downloaded version runs once before it replaces the old ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **windows:** an oversized or unreadable .gitignore no longer ends the ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))


### Performance

* **index:** a save costs what it changed, and waits for no work on the ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **lsp:** a range of semantic tokens reads the file once a version, ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))
* **resolve:** a new or removed file resolves again only what it moves ([d11d8d5](https://github.com/developerz-ai/universal-lsp/commit/d11d8d5e7b554f5f044cb57d1dc9a31cc40a3b33))


### Documentation

* CLAUDE.md says what ships today, not that the engine is unwritten ([#409](https://github.com/developerz-ai/universal-lsp/issues/409)) ([36719c4](https://github.com/developerz-ai/universal-lsp/commit/36719c4c32e2091a0d62abb8d10d6b44f54e41d3))
* say who maintains ulsp, shorten the front door, and map CodeGraph to it ([#415](https://github.com/developerz-ai/universal-lsp/issues/415)) ([6d91c0c](https://github.com/developerz-ai/universal-lsp/commit/6d91c0cc89202a5d28eff9454381f3a82a4a0bbe))

## [0.7.0](https://github.com/developerz-ai/universal-lsp/compare/v0.6.0...v0.7.0) (2026-12-21)


### Features

* **index:** changes_since pairs a renamed definition by its name-free body shape ([02aaf4f](https://github.com/developerz-ai/universal-lsp/commit/02aaf4f2b322dcdb3121a4ff2c5849e408dfb7d3))
* **plugins:** the daemon serves installed plugins, through the workspace's language registry everywhere ([#357](https://github.com/developerz-ai/universal-lsp/issues/357)) ([02aaf4f](https://github.com/developerz-ai/universal-lsp/commit/02aaf4f2b322dcdb3121a4ff2c5849e408dfb7d3))
* **resolve:** extension functions are members of their receiver: Kotlin, C# (when provably in scope), Dart and Scala 3 as candidates ([02aaf4f](https://github.com/developerz-ai/universal-lsp/commit/02aaf4f2b322dcdb3121a4ff2c5849e408dfb7d3))
* **resolve:** property reads are references in C# and its siblings; a qualifier capture is the receiver ([02aaf4f](https://github.com/developerz-ai/universal-lsp/commit/02aaf4f2b322dcdb3121a4ff2c5849e408dfb7d3))
* **types:** Tier 3 inference for Swift and C, with per-language hover styles ([02aaf4f](https://github.com/developerz-ai/universal-lsp/commit/02aaf4f2b322dcdb3121a4ff2c5849e408dfb7d3))


### Bug Fixes

* **gate:** size every gate pool from the memory budget ([#396](https://github.com/developerz-ai/universal-lsp/issues/396)) ([1881beb](https://github.com/developerz-ai/universal-lsp/commit/1881beb054ecad95b316c9896f7cc035f7b736a1))
* **resolve:** no wrong certain edges on hono; Java switch labels, shadowing variables and same-package imports resolve correctly ([#387](https://github.com/developerz-ai/universal-lsp/issues/387), [#389](https://github.com/developerz-ai/universal-lsp/issues/389)) ([02aaf4f](https://github.com/developerz-ai/universal-lsp/commit/02aaf4f2b322dcdb3121a4ff2c5849e408dfb7d3))


### Performance

* **scripts:** the script tests fit a per-test CPU budget, and the C++ guards read source 5x faster ([02aaf4f](https://github.com/developerz-ai/universal-lsp/commit/02aaf4f2b322dcdb3121a4ff2c5849e408dfb7d3))

## [0.6.0](https://github.com/developerz-ai/universal-lsp/compare/v0.5.0...v0.6.0) (2026-12-20)


### Features

* **analysis:** more certain calls, and typed receivers for Ruby, C#, Kotlin and PHP ([#336](https://github.com/developerz-ai/universal-lsp/issues/336)) ([4abd16f](https://github.com/developerz-ai/universal-lsp/commit/4abd16f3d5dc9b51f3793cf7d147739c6040d9db))
* **cli:** ulsp report turns a crash, logs and environment into a shareable issue ([#347](https://github.com/developerz-ai/universal-lsp/issues/347)) ([ee649fd](https://github.com/developerz-ai/universal-lsp/commit/ee649fd048b2be892cd3642adb9d5cbbb5081f38))
* **scripts:** bin/pr works review threads and failing CI end to end ([#355](https://github.com/developerz-ai/universal-lsp/issues/355)) ([71f9e54](https://github.com/developerz-ai/universal-lsp/commit/71f9e54749759646ff6d732bece366d8b3e84890))


### Bug Fixes

* hardening batch — sanitizer and CI issues, tracker verification, three quadratics removed ([#366](https://github.com/developerz-ai/universal-lsp/issues/366)) ([7059f51](https://github.com/developerz-ai/universal-lsp/commit/7059f51f47f292a9bd5380bb9ccbe33e4a441699))


### Performance

* **types:** a waiting constraint wakes only when what it waits on changes ([#353](https://github.com/developerz-ai/universal-lsp/issues/353)) ([c36c75d](https://github.com/developerz-ai/universal-lsp/commit/c36c75d6c2fb6a37babfc4bd758ae2ef595293d4))
* **types:** build the type rule index once per language, not once per file ([#367](https://github.com/developerz-ai/universal-lsp/issues/367)) ([51a77a6](https://github.com/developerz-ai/universal-lsp/commit/51a77a6e9cde3ef25c2a11cb6d58410cb83b710a))

## [0.5.0](https://github.com/developerz-ai/universal-lsp/compare/v0.4.1...v0.5.0) (2026-12-17)


### Features

* **daemon:** one daemon survives killed clients, bad caches and ten projects at once ([#328](https://github.com/developerz-ai/universal-lsp/issues/328)) ([ae1890a](https://github.com/developerz-ai/universal-lsp/commit/ae1890ab2486a040638759ede58d43b0bebcc826))
* **plugins:** load a language when it is first used ([#324](https://github.com/developerz-ai/universal-lsp/issues/324)) ([55aa700](https://github.com/developerz-ai/universal-lsp/commit/55aa7008482d6e3096bbc79c57a9c4871eafde5d))


### Bug Fixes

* **build:** keep a cached clang PCH inside its own checkout ([#331](https://github.com/developerz-ai/universal-lsp/issues/331)) ([fd31956](https://github.com/developerz-ai/universal-lsp/commit/fd319565ad161b2febf17c45498d620e8a5e28df))
* **macos:** read errors, unreadable snapshots and strict umasks behave as on Linux ([#332](https://github.com/developerz-ai/universal-lsp/issues/332)) ([f270185](https://github.com/developerz-ai/universal-lsp/commit/f270185ddf81f00951cd838328243156cd9dbc9a))
* **qa:** restore the nightly's Rust score, and compile its macOS tests ([#315](https://github.com/developerz-ai/universal-lsp/issues/315)) ([ca871a3](https://github.com/developerz-ai/universal-lsp/commit/ca871a3855a3d318e9cdbaab800aff67e917cd41))
* **test:** the slot tests know their workspace by identity, not spelling ([#346](https://github.com/developerz-ai/universal-lsp/issues/346)) ([c911a11](https://github.com/developerz-ai/universal-lsp/commit/c911a11bdcb1cd841b151da09c1f33bab6908092))


### Performance

* warm queries and saves do half the work ([#323](https://github.com/developerz-ai/universal-lsp/issues/323)) ([b54d878](https://github.com/developerz-ai/universal-lsp/commit/b54d87875dfaaa3eb1f8c4343a11668b56c91fcd))

## [0.4.1](https://github.com/developerz-ai/universal-lsp/compare/v0.4.0...v0.4.1) (2026-12-16)


### Bug Fixes

* **cache:** a cache written by 0.3.0 is rebuilt, not misread ([#319](https://github.com/developerz-ai/universal-lsp/issues/319)) ([74a72cc](https://github.com/developerz-ai/universal-lsp/commit/74a72cc5fe27c3e6a572781cfe9353b003e2494e))
* **tests:** make engine process test helpers portable to macOS ([#313](https://github.com/developerz-ai/universal-lsp/issues/313)) ([699a590](https://github.com/developerz-ai/universal-lsp/commit/699a5904f95cc21b2c95c2395920e10592bb8653))

## [0.4.0](https://github.com/developerz-ai/universal-lsp/compare/v0.3.0...v0.4.0) (2026-12-16)


### Features

* **daemon:** unload a workspace nobody used for an hour, sessions attached or not ([#314](https://github.com/developerz-ai/universal-lsp/issues/314)) ([455c7ee](https://github.com/developerz-ai/universal-lsp/commit/455c7eea6395d966f415e39d835e1008712c9738))
* **install:** register clients with the shared daemon ([#302](https://github.com/developerz-ai/universal-lsp/issues/302)) ([56da8b0](https://github.com/developerz-ai/universal-lsp/commit/56da8b0168c1b18ab494b0505764122e7e97e4b5))


### Bug Fixes

* **cpp:** a function declared in a header and defined elsewhere is one symbol ([#312](https://github.com/developerz-ai/universal-lsp/issues/312)) ([30962a5](https://github.com/developerz-ai/universal-lsp/commit/30962a5d3fc9694a4f0c20fc7578f80fa34b327d))
* **qa:** re-pin ripgrep smoke RSS after runner image change ([#311](https://github.com/developerz-ai/universal-lsp/issues/311)) ([a3288af](https://github.com/developerz-ai/universal-lsp/commit/a3288af4cb1510653ac5fd84ee02ff6f276d9972))

## [0.3.0](https://github.com/developerz-ai/universal-lsp/compare/v0.2.1...v0.3.0) (2026-12-15)


### Features

* answers follow each language's own name rules, with plugin colours and cheaper queries ([#247](https://github.com/developerz-ai/universal-lsp/issues/247)) ([a08983f](https://github.com/developerz-ai/universal-lsp/commit/a08983fc29c81ac918fde9fc0ba4f77b53505ab2))
* **extract:** Preserve declaration-time binding for C++ using declarations ([#240](https://github.com/developerz-ai/universal-lsp/issues/240)) ([1efd381](https://github.com/developerz-ai/universal-lsp/commit/1efd38119cbd75b4fe6216208149c882162b4d08))
* finish CLI and agent power features (F4-F15, check-layers, install --hooks, exports, history) ([#150](https://github.com/developerz-ai/universal-lsp/issues/150)) ([d69df18](https://github.com/developerz-ai/universal-lsp/commit/d69df18fe85679e51904f8dd545c9f87b27bdd5f))
* plugin install, MCP depth, lookahead completion, hardened watching, lazy languages ([#288](https://github.com/developerz-ai/universal-lsp/issues/288)) ([9236832](https://github.com/developerz-ai/universal-lsp/commit/9236832ee7fc96ed001d30af5aed315fae5b2e37))
* **portability:** add native Windows daemon and verify GCC 13 Release ([#170](https://github.com/developerz-ai/universal-lsp/issues/170)) ([be28fa1](https://github.com/developerz-ai/universal-lsp/commit/be28fa18d375dd290d57fc6f7a18ce10292e390e)), closes [#163](https://github.com/developerz-ai/universal-lsp/issues/163)
* receiver rules (P1.5) live in plugins; a chain's tail is never its receiver ([#142](https://github.com/developerz-ai/universal-lsp/issues/142)) ([23e2e4d](https://github.com/developerz-ai/universal-lsp/commit/23e2e4d6287cee84abefb0f801615da1afb19de1))
* **resolve:** bring Kotlin, Swift, Elixir, C#, Java and PHP to Tier 2 ([#148](https://github.com/developerz-ai/universal-lsp/issues/148)) ([fb5c8da](https://github.com/developerz-ai/universal-lsp/commit/fb5c8da9437503425ab485b4a1a9b29e4356c69f))
* robust parsing, faster search, Go/Java/Rust types, deeper language rules ([#287](https://github.com/developerz-ai/universal-lsp/issues/287)) ([3571deb](https://github.com/developerz-ai/universal-lsp/commit/3571deb92d74b2ef3701ae392ae47766a7139dfc))
* **types:** Tier 3 depth — generics, interfaces, cross-file members, Python, diagnostics, SCIP precision ([674df53](https://github.com/developerz-ai/universal-lsp/commit/674df53b36ee469aaea323c7d6bada3085a74679))


### Bug Fixes

* add format version marker and language field to checkpoint records ([#167](https://github.com/developerz-ai/universal-lsp/issues/167)) ([4b0420b](https://github.com/developerz-ai/universal-lsp/commit/4b0420bd620b5512c5691759ce88cdfe1e5f445f))
* **cache:** publish workspace markers from the opened checkout ([#172](https://github.com/developerz-ai/universal-lsp/issues/172)) ([7356998](https://github.com/developerz-ai/universal-lsp/commit/73569985f934f51625f99f34ab107e45b2dd3eea)), closes [#171](https://github.com/developerz-ai/universal-lsp/issues/171)
* capture cancellation latency baseline at stop request ([#190](https://github.com/developerz-ai/universal-lsp/issues/190)) ([7007d15](https://github.com/developerz-ai/universal-lsp/commit/7007d15d947633703809868b841b0c31d392a8df))
* correct sanitizer budget detection in latency test to use __has_feature() ([#191](https://github.com/developerz-ai/universal-lsp/issues/191)) ([a6a6e25](https://github.com/developerz-ai/universal-lsp/commit/a6a6e25397906791f5a908cf062b9ac7e5993c8d))
* **dev:** make parallel agent worktrees share build caches safely ([#180](https://github.com/developerz-ai/universal-lsp/issues/180)) ([ad2f7a1](https://github.com/developerz-ai/universal-lsp/commit/ad2f7a19dc936d6441992868c695cd6813e5325d))
* Fix the daemon readiness test and GCC 13 Release build ([#181](https://github.com/developerz-ai/universal-lsp/issues/181)) ([0d0eb97](https://github.com/developerz-ai/universal-lsp/commit/0d0eb977e26f13fa6d066a1d7957c5cccab10f9f))
* **gate:** Size gate concurrency to the available memory ([#220](https://github.com/developerz-ai/universal-lsp/issues/220)) ([37b198a](https://github.com/developerz-ai/universal-lsp/commit/37b198aced8ee9eab78351202701d4d72a3418fd))
* **gate:** size gate workers by memory and probe linker relr support ([#225](https://github.com/developerz-ai/universal-lsp/issues/225)) ([3027309](https://github.com/developerz-ai/universal-lsp/commit/3027309a2a1b5db2682127a14af958732652ca92))
* impact/relations follow certain edges by default; qualified C++ names resolve through the namespace path ([#161](https://github.com/developerz-ai/universal-lsp/issues/161)) ([db9d121](https://github.com/developerz-ai/universal-lsp/commit/db9d121eae65d276d118efa92ecb5e7a58100b9c))
* install clang in setup and serialise the LSP latency test ([#205](https://github.com/developerz-ai/universal-lsp/issues/205)) ([56991f8](https://github.com/developerz-ai/universal-lsp/commit/56991f8662675559f48d8d7d7f9d95a055f60f4c))
* install with private groups, and never lose or half-write a user's files ([#246](https://github.com/developerz-ai/universal-lsp/issues/246)) ([7201ae7](https://github.com/developerz-ai/universal-lsp/commit/7201ae73b41179d9fd7e05410f77bafbc9341680))
* **lsp:** resolve Python definitions and keyword arguments correctly ([#159](https://github.com/developerz-ai/universal-lsp/issues/159)) ([81880df](https://github.com/developerz-ai/universal-lsp/commit/81880df80ba8432b0e1e647a17ab160326f227b3))
* pay off review debt of [#139](https://github.com/developerz-ai/universal-lsp/issues/139), [#144](https://github.com/developerz-ai/universal-lsp/issues/144) and [#142](https://github.com/developerz-ai/universal-lsp/issues/142) ([#155](https://github.com/developerz-ai/universal-lsp/issues/155)) ([f9a050e](https://github.com/developerz-ai/universal-lsp/commit/f9a050e44d9bc82844810c42c6f9754fc00d9bf7))
* **query:** correct truncated flag for heuristic impact after merge ([#169](https://github.com/developerz-ai/universal-lsp/issues/169)) ([9da8d23](https://github.com/developerz-ai/universal-lsp/commit/9da8d23ec62e0f12fb504bb419fe6b228e48c6cf))
* record Java SCIP baseline so the nightly gate passes ([#280](https://github.com/developerz-ai/universal-lsp/issues/280)) ([cc6c962](https://github.com/developerz-ai/universal-lsp/commit/cc6c9627fbced51e27f595cba26c0e39fb1700a1))
* record Rust SCIP baseline so nightly gate passes ([#285](https://github.com/developerz-ai/universal-lsp/issues/285)) ([71d0c52](https://github.com/developerz-ai/universal-lsp/commit/71d0c521edfabfc9335e1be0e17aefeb73229237))
* **resolve:** Correct C++ namespace type resolution and qualified symbol lookup ([#215](https://github.com/developerz-ai/universal-lsp/issues/215)) ([cc2cbc2](https://github.com/developerz-ai/universal-lsp/commit/cc2cbc29e06fcba64e3dc0bdcba418cd402c7afb))
* **resolve:** honor same-file C++ using directives for parameter types ([#179](https://github.com/developerz-ai/universal-lsp/issues/179)) ([63b93ee](https://github.com/developerz-ai/universal-lsp/commit/63b93eee4b3fad98f91263e3a0653bbe36917547))
* **resolve:** Prevent unsafe C++ include closures from certifying the wrong type ([#229](https://github.com/developerz-ai/universal-lsp/issues/229)) ([0cb4c9e](https://github.com/developerz-ai/universal-lsp/commit/0cb4c9e5078d4b766ff922b4693332287799b450))
* **resolve:** resolve C++ namespace aliases in lookups ([#223](https://github.com/developerz-ai/universal-lsp/issues/223)) ([8654fca](https://github.com/developerz-ai/universal-lsp/commit/8654fca67fbe2684988cce681e7e4b5a191fb8f0))
* **resolve:** resolve global-scope C++ refs through included headers ([#219](https://github.com/developerz-ai/universal-lsp/issues/219)) ([0a06be3](https://github.com/developerz-ai/universal-lsp/commit/0a06be37892712fc51611fe69efd42f29dcf8cea))
* **resolve:** Resolve header-local C++ callables within the including translation unit ([#265](https://github.com/developerz-ai/universal-lsp/issues/265)) ([cc58100](https://github.com/developerz-ai/universal-lsp/commit/cc581006c71e1a9c40beda3c318ba5788e1ac676))
* **resolve:** respect C++ internal linkage across include visibility ([#147](https://github.com/developerz-ai/universal-lsp/issues/147)) ([425be33](https://github.com/developerz-ai/universal-lsp/commit/425be335906539f097c118f0e6f4fbcf1d894f99)), closes [#135](https://github.com/developerz-ai/universal-lsp/issues/135)
* restore Nightly QA — prototyped grammar scanners, clang asan, baseline-graded smoke ([#139](https://github.com/developerz-ai/universal-lsp/issues/139)) ([0ff058f](https://github.com/developerz-ai/universal-lsp/commit/0ff058f7d3ff05a1f9d4364b5916db89f5f60dbd))
* stop per-edit checkpoints and purge idle heaps so a long session's RSS stays flat ([#132](https://github.com/developerz-ai/universal-lsp/issues/132)) ([2f74352](https://github.com/developerz-ai/universal-lsp/commit/2f7435268028299988525300f9707d88db342b92))
* stop segfault in Lua unterminated-token robustness extraction ([#293](https://github.com/developerz-ai/universal-lsp/issues/293)) ([e430a04](https://github.com/developerz-ai/universal-lsp/commit/e430a04e0ef600bfcde94ba17d71699b15c30baf))
* **test:** split persistence truncation sweep to fit clang CI time budget ([#168](https://github.com/developerz-ai/universal-lsp/issues/168)) ([b7e6461](https://github.com/developerz-ai/universal-lsp/commit/b7e64617c9502f6a8aee3a78ae446f7ca33d1415))


### Performance

* **cache:** reduce warm index memory and persisted graph size ([#173](https://github.com/developerz-ai/universal-lsp/issues/173)) ([53135e7](https://github.com/developerz-ai/universal-lsp/commit/53135e739a444fb07b48494d58b684cb83648b26))
* **ci:** clang-tidy result cache + TSan-safe concurrency waits ([#158](https://github.com/developerz-ai/universal-lsp/issues/158)) ([3da618f](https://github.com/developerz-ai/universal-lsp/commit/3da618f0ac5d42129a9613049283f733c9cf7f15))
* faster graph-lite walks and ranks, tested language bindings, CI in ~3 min ([#286](https://github.com/developerz-ai/universal-lsp/issues/286)) ([56fa470](https://github.com/developerz-ai/universal-lsp/commit/56fa470ba477202f010847415fb7f2d763d45b44))
* finish engine cache, daemon isolation and perf gates (plan 101 slices 12, 16, 23) ([#145](https://github.com/developerz-ai/universal-lsp/issues/145)) ([67e8a63](https://github.com/developerz-ai/universal-lsp/commit/67e8a63657dfd7745792efbfe6e481d9f8474f98))
* **graph-lite:** faster walks, batches and PageRank; one owner per OS resource ([#241](https://github.com/developerz-ai/universal-lsp/issues/241)) ([f893749](https://github.com/developerz-ai/universal-lsp/commit/f893749f62d44c9594b5442c7cff69d7131e6e6d))
* **python:** keep parameters out of the symbol table; re-pin the django bench ([#230](https://github.com/developerz-ai/universal-lsp/issues/230)) ([12cd233](https://github.com/developerz-ai/universal-lsp/commit/12cd2335332a448324098a74b8a5da3c90ddea00))
* queries compile two to six times faster, and the tests with them ([#253](https://github.com/developerz-ai/universal-lsp/issues/253)) ([59028a9](https://github.com/developerz-ai/universal-lsp/commit/59028a91b7fd96f8a0c13ae2e24ff0d66e7e2c0b))
* **tests:** fast suite on every core — -O2 vendored code, per-language TEST_P, sized inputs, sleep + time-budget guards ([#149](https://github.com/developerz-ai/universal-lsp/issues/149)) ([b706a41](https://github.com/developerz-ai/universal-lsp/commit/b706a417c82fabe99f69dc379331c696c221fc19))

## [0.2.1](https://github.com/developerz-ai/universal-lsp/compare/v0.2.0...v0.2.1) (2026-12-08)


### Bug Fixes

* skip UBSan function-type check on grammar scanners only ([#128](https://github.com/developerz-ai/universal-lsp/issues/128)) ([5e7cd49](https://github.com/developerz-ai/universal-lsp/commit/5e7cd49a688e31b3ec8f8f7c120f3bb89f6391bb))

## [0.2.0](https://github.com/developerz-ai/universal-lsp/compare/v0.1.0...v0.2.0) (2026-12-08)


### Features

* cache hygiene — last-use stamp, root identity, sweep, `ulsp cache ls|prune` ([#120](https://github.com/developerz-ai/universal-lsp/issues/120)) ([449c346](https://github.com/developerz-ai/universal-lsp/commit/449c346ca4a590f8e6fcc82f1dfe52304d88c93c))


### Bug Fixes

* build the release on macOS and Windows, and rehearse it nightly ([#124](https://github.com/developerz-ai/universal-lsp/issues/124)) ([4b4d5a0](https://github.com/developerz-ai/universal-lsp/commit/4b4d5a017899ed38ef896946dcdf9ee95d1a6734))

## [0.1.0](https://github.com/developerz-ai/universal-lsp/compare/v0.0.1...v0.1.0) (2026-12-08)


### Features

* 35+ more languages at Tier 1 + tags (C#, PHP, Kotlin, Swift, Elixir, GDScript, SQL, Terraform, Vue, Svelte, …) ([#77](https://github.com/developerz-ai/universal-lsp/issues/77)) ([eb4f7dd](https://github.com/developerz-ai/universal-lsp/commit/eb4f7dd522724e5031c6f8a63a87598355ece7ac))
* add external ABI reference bindings ([#26](https://github.com/developerz-ai/universal-lsp/issues/26)) ([be56c9a](https://github.com/developerz-ai/universal-lsp/commit/be56c9a4d9751fbdf0e1879a504482bb439390a8))
* agent power features — dedup handles, diff impact, repo map, structural search, safe edits, agent packs, evals ([#92](https://github.com/developerz-ai/universal-lsp/issues/92)) ([def9da4](https://github.com/developerz-ai/universal-lsp/commit/def9da436934753115cdf2f92d44b98eb78d627b))
* dev QA harness — corpus smoke, MCP sessions, codegraph differential, soak, sandbox, evals ([#72](https://github.com/developerz-ai/universal-lsp/issues/72)) ([2f17741](https://github.com/developerz-ai/universal-lsp/commit/2f17741bcbb37c0f2581392cdbd18c70a01c68f1))
* distribution channels (install.sh, npm/npx, Homebrew, scoop, winget, deb/rpm) + verified self-update ([#76](https://github.com/developerz-ai/universal-lsp/issues/76)) ([1776cf0](https://github.com/developerz-ai/universal-lsp/commit/1776cf00bd3ee6fd89987469651d5dbdca5dd521))
* engine runtime core — errors, arenas, pools, cancellation, snapshots, UTF-8/16/32 positions ([#59](https://github.com/developerz-ai/universal-lsp/issues/59)) ([81e878e](https://github.com/developerz-ai/universal-lsp/commit/81e878e692831bb7b1de93f96c90113960c0b78e))
* full LSP surface — navigation, references, rename, hierarchies, semantic tokens, hover, completion ([#80](https://github.com/developerz-ai/universal-lsp/issues/80)) ([9a21aba](https://github.com/developerz-ai/universal-lsp/commit/9a21aba16bbbd0397c55dc8087ec1f1291ed3569))
* graph-lite format v2 + snapshots, batches, algorithms (supersedes [#61](https://github.com/developerz-ai/universal-lsp/issues/61), [#62](https://github.com/developerz-ai/universal-lsp/issues/62)) ([#64](https://github.com/developerz-ai/universal-lsp/issues/64)) ([b7f58a4](https://github.com/developerz-ai/universal-lsp/commit/b7f58a423038e198f439a141668570c61a4ed7e5))
* **graph-lite:** add startup version compatibility check ([#31](https://github.com/developerz-ai/universal-lsp/issues/31)) ([7042353](https://github.com/developerz-ai/universal-lsp/commit/7042353aee966624a8bd500699d06e0243011abc))
* **graph-lite:** contiguous forward+reverse adjacency storage ([#22](https://github.com/developerz-ai/universal-lsp/issues/22)) ([5526546](https://github.com/developerz-ai/universal-lsp/commit/5526546473c8723a9f622253922a4f66fc5e576b))
* **graph-lite:** make the public surface a C ABI ([#9](https://github.com/developerz-ai/universal-lsp/issues/9)) ([4988e6a](https://github.com/developerz-ai/universal-lsp/commit/4988e6a7da32a30032a0c3eabfbbb4fc74f66ecd))
* JSON-RPC transport, MCP + LSP servers, ulsp binary (slice 13/15 base) ([#67](https://github.com/developerz-ai/universal-lsp/issues/67)) ([057c346](https://github.com/developerz-ai/universal-lsp/commit/057c34604352df671faad1ed7dc9b213ce0641db))
* MCP tools — explore (dz-compatible), impact on diffs, repo map, structural search, safe symbol edits ([#71](https://github.com/developerz-ai/universal-lsp/issues/71)) ([d4b73b2](https://github.com/developerz-ai/universal-lsp/commit/d4b73b2d68cada22e4c236cc175f7f25f5b48d3e))
* near-zero idle daemon — lazy pools, idle exit, systemd/launchd socket activation, sandboxed service ([#79](https://github.com/developerz-ai/universal-lsp/issues/79)) ([5686610](https://github.com/developerz-ai/universal-lsp/commit/568661070d1a60a0e1ce9560c66ba21c0edbb5ce))
* official plugins for 10 languages; plugin tables drive extraction ([#69](https://github.com/developerz-ai/universal-lsp/issues/69)) ([b93e36f](https://github.com/developerz-ai/universal-lsp/commit/b93e36fe6f44f447c0e3ef7ae8a8320ed05ed434))
* parsing, FileFacts, cross-file resolution, symbol search (slices 09–11) ([#66](https://github.com/developerz-ai/universal-lsp/issues/66)) ([651c924](https://github.com/developerz-ai/universal-lsp/commit/651c924051a1276577f7d0ffaa9e1aebd0a7c271))
* pin graph-lite persistence v1 format with verified atomic loads and saves ([#46](https://github.com/developerz-ai/universal-lsp/issues/46)) ([4474f07](https://github.com/developerz-ai/universal-lsp/commit/4474f07e490e59e25bb5392e0bd6062f903f619e))
* release-please automation, release notes, version sync, README polish ([#90](https://github.com/developerz-ai/universal-lsp/issues/90)) ([7cc272e](https://github.com/developerz-ai/universal-lsp/commit/7cc272ee7f897d176c50a3bfb460f144824f5806))
* shared daemon, many teams × many repos, lazy on-demand workspaces, cross-process single-writer cache ([#73](https://github.com/developerz-ai/universal-lsp/issues/73)) ([8df8c9c](https://github.com/developerz-ai/universal-lsp/commit/8df8c9cd0c982ed94092be04462ece1e18e25750))
* static release builds, signed releases, GHCR multi-arch images ([#68](https://github.com/developerz-ai/universal-lsp/issues/68)) ([7220698](https://github.com/developerz-ai/universal-lsp/commit/72206983014123d708e4ccc66ef4b421852111a2))
* Tier 3 type engine — HM unification with occurs check, budgets, provenance; Lua + TypeScript ([#83](https://github.com/developerz-ai/universal-lsp/issues/83)) ([574fd6b](https://github.com/developerz-ai/universal-lsp/commit/574fd6bb46364b6ff0ea65f48803d90a64c13e79))
* vendor tree-sitter + 14 grammars, Lua 5.4, yyjson, Asio, xxHash, unordered_dense, mimalloc ([#60](https://github.com/developerz-ai/universal-lsp/issues/60)) ([d44b49b](https://github.com/developerz-ai/universal-lsp/commit/d44b49b9a5d987b1cad5ccdb3d448b06b44f7633))
* workspace indexer, persistent cache, ulsp CLI verbs (slices 12, 14) ([#70](https://github.com/developerz-ai/universal-lsp/issues/70)) ([e0c5483](https://github.com/developerz-ai/universal-lsp/commit/e0c5483978d1344f558004fbd7ed0968295d19f9))
* workspace walk/watch/settle + Lua 5.4 plugin system (slices 08, 17) ([#65](https://github.com/developerz-ai/universal-lsp/issues/65)) ([58ed0af](https://github.com/developerz-ai/universal-lsp/commit/58ed0afd3acdfc6815300122490881395fa693f9))


### Bug Fixes

* batch fleet work into at most five PRs per day ([#42](https://github.com/developerz-ai/universal-lsp/issues/42)) ([0bc9612](https://github.com/developerz-ai/universal-lsp/commit/0bc96129e9ab4b3cb69c292d2d1009e3179d9f5f))
* build all grammars with -fno-strict-aliasing; re-pin grammars with fixed array.h ([#103](https://github.com/developerz-ai/universal-lsp/issues/103)) ([e23868a](https://github.com/developerz-ai/universal-lsp/commit/e23868aca9e0bd3fbcd0f861cba0bd1edc1fe97f))
* **build:** declare preset schema v5 so CMake 3.24 can read both preset files ([#36](https://github.com/developerz-ai/universal-lsp/issues/36)) ([8bedb9d](https://github.com/developerz-ai/universal-lsp/commit/8bedb9d0916c11c7c8783f22d9e145935c2424b0))
* C++ nested namespaces, monorepo package imports, leaner explore, fast hook — beat codegraph on evals ([#110](https://github.com/developerz-ai/universal-lsp/issues/110)) ([41b3102](https://github.com/developerz-ai/universal-lsp/commit/41b310275152be5355adf735116442f9b5a1066c))
* close two holes CI found on the first run ([e4d3da9](https://github.com/developerz-ai/universal-lsp/commit/e4d3da99d90b12430a50d0fb4c2a005892dfd8b4))
* ctest runs one worker per core, never every test at once ([#85](https://github.com/developerz-ai/universal-lsp/issues/85)) ([b93778f](https://github.com/developerz-ai/universal-lsp/commit/b93778f82d2c79f4f024be0e171106fbb07efb31))
* keep release-please changelogs out of Biome ([#115](https://github.com/developerz-ai/universal-lsp/issues/115)) ([dec510d](https://github.com/developerz-ai/universal-lsp/commit/dec510d1e09d174270ed8c982bc24768b05e4512))
* **public-tree:** no internal MCP service in the tree, and a guard ([#33](https://github.com/developerz-ai/universal-lsp/issues/33)) ([5c0983f](https://github.com/developerz-ai/universal-lsp/commit/5c0983f7f464a2ac487ac5d0015a0b4d5d72633c))
* QA round 1 — per-file failure isolation, vendored excludes, callers precision, strict tool args, GCC release build ([#75](https://github.com/developerz-ai/universal-lsp/issues/75)) ([d5a8d6b](https://github.com/developerz-ai/universal-lsp/commit/d5a8d6b9fbe714507bbc5659a0b1e0b6ad4e46ca))
* release-build segfault in Haskell parsing + optimized-build grammar smoke ([#102](https://github.com/developerz-ai/universal-lsp/issues/102)) ([2d4cfa4](https://github.com/developerz-ai/universal-lsp/commit/2d4cfa431db43890f9f6742be96d6dd5a03bb888))
* restrict graph-lite shared-library exports ([#29](https://github.com/developerz-ai/universal-lsp/issues/29)) ([04b7847](https://github.com/developerz-ai/universal-lsp/commit/04b7847600112ac68f152649d94877e4f5333899))
* **setup:** a failed apt-get update no longer fails setup before the install ([#25](https://github.com/developerz-ai/universal-lsp/issues/25)) ([73d0ab5](https://github.com/developerz-ai/universal-lsp/commit/73d0ab5585fa8efe1e46adc4c39c63363d3c52ce))
* **setup:** install the missing required apt packages on a passwordless-sudo box ([#16](https://github.com/developerz-ai/universal-lsp/issues/16)) ([2b581a2](https://github.com/developerz-ai/universal-lsp/commit/2b581a2c3cf731cb94745c1e15950db6c65c6b27))
* the public-tree guard narrows the tree with git grep ([#100](https://github.com/developerz-ai/universal-lsp/issues/100)) ([88c7515](https://github.com/developerz-ai/universal-lsp/commit/88c7515f95182e786c0c448abf21e6fdcc5e0d45))
* the release image copies the signing key its configure reads ([#94](https://github.com/developerz-ai/universal-lsp/issues/94)) ([2bcf8af](https://github.com/developerz-ai/universal-lsp/commit/2bcf8af5ddd1768507ec4abed3528e46f25e9827))
* tidy scope fails closed on any unowned non-prose file; file before passthrough args ([#81](https://github.com/developerz-ai/universal-lsp/issues/81)) ([0d98a07](https://github.com/developerz-ai/universal-lsp/commit/0d98a07de6c4761307b190d1a00d3cda1c10968b))


### Performance

* committer memory, incremental checkpoint, cache size, perf gates ([#96](https://github.com/developerz-ai/universal-lsp/issues/96)) ([8f5c512](https://github.com/developerz-ai/universal-lsp/commit/8f5c512db1f60c1e11df3ca010f3f9f781b513a4))
* incremental checkpoint + read model, single-owner facts, mmap warm start ([#74](https://github.com/developerz-ai/universal-lsp/issues/74)) ([40ef0b3](https://github.com/developerz-ai/universal-lsp/commit/40ef0b312637687e80ca6c8613c988f0683e3d69))
* meet the memory and cache targets on developerz.ai; gate them ([#111](https://github.com/developerz-ai/universal-lsp/issues/111)) ([53fc255](https://github.com/developerz-ai/universal-lsp/commit/53fc255371a17674d1d2dcbdd6d39c9ceb5b12e4))


### Documentation

* ADRs 0005–0014, spec amendments, doc staleness ([#56](https://github.com/developerz-ai/universal-lsp/issues/56)) ([8aba847](https://github.com/developerz-ai/universal-lsp/commit/8aba847ef9f3e97fc16db1998e5bd9c2bd149cb0))
* declare health brief checks as `## Rows` ids ([#20](https://github.com/developerz-ai/universal-lsp/issues/20)) ([cc507bd](https://github.com/developerz-ai/universal-lsp/commit/cc507bd145b51168c472a16c00cd851e01c060dc))
* link issue templates by file so doc-links guard resolves ([#21](https://github.com/developerz-ai/universal-lsp/issues/21)) ([03db3e2](https://github.com/developerz-ai/universal-lsp/commit/03db3e23fa5ef9fd9cdf3df8cc41fad2d2ec2a0c))
* plan 101 to finish the engine, QA it and replace codegraph ([#55](https://github.com/developerz-ai/universal-lsp/issues/55)) ([3e134ae](https://github.com/developerz-ai/universal-lsp/commit/3e134ae8411533526e888f545b0efe95e9b17730))

## 0.0.x: before the first release

Hand-written while there was no release automation. Everything here ships in 0.1.0.

### Added

- Release pipeline: a `release-static` preset (LTO, per-architecture baseline,
  musl-static on Linux), tarballs for five targets with separate debug symbols,
  `SHA256SUMS`, a CycloneDX SBOM, cosign keyless signing and build-provenance
  attestations; multi-arch `ulsp` and `ulsp-ci` images on GHCR with `latest`
  promoted only to a green `main` ([releasing.md](docs/engine/releasing.md)).
- Repository foundation: CMake + presets (`dev`, `asan`, `release`), GoogleTest +
  CTest wiring, a three-tier gate (`bin/check --files` / `--changed` / full),
  and CI with a matrix build, a standalone graph-lite build, and a sanitizer job.
- Mechanical guards for the one-way dependency rule
  (`graph-lite-vocabulary`, `graph-lite-boundary`), plus `max-file-loc` and
  `doc-links` — each with its own test.
- The documentation set: [spec](docs/spec.md), [research findings](docs/research/things-to-know.md),
  per-subsystem design docs, three ADRs, and the standards.
- External ABI reference bindings (Ruby, JavaScript, Python probes under
  `bindings/`) that load graph-lite through its C ABI (#26).
- PR cadence standard: fleet work batched into at most five PRs per day
  ([pr-cadence.md](https://github.com/developerz-ai/universal-lsp/blob/v1.3.0/docs/standards/pr-cadence.md), #42).
- Public-tree guard (`scripts/public-tree.test.ts`): no internal host, private
  reference or home directory in the tree (#33).
- ADRs 0005–0014 and spec amendments for plan 101: language tiers, graph-lite CSR
  storage, format v2 and thread contract, symbol keys, candidate edges, vendored
  dependencies, the MCP tool surface, process modes, cache location; numeric
  targets in [performance.md](docs/engine/performance.md).
- Engine runtime core (`engine/include/engine/{core,text}/`): error hierarchy and
  `Result<T>`, strong ids, per-job arena with ASan poisoning, interactive (sticky)
  and background (LPT) worker pools, per-file cancellation generations, strand,
  published snapshots, mapped files, injected clock, rotating JSON-lines log,
  striped metrics, C-handle owners; UTF-8/16/32 position conversion and the line
  index. `ulsp_add_test` gains `LABELS` (`concurrency` marks the TSan lane's suites).

### Fixed

- `bin/setup`: a failed `apt-get update` no longer aborts before the install (#25).
- Preset files declare schema v5 so CMake 3.24 reads them (#36).
- CI never cancels runs on `main`; one toolchain pin and one local gate (#44).
- graph-lite standalone isolation documented with its failure evidence
  ([standalone-isolation.md](docs/graph-lite/standalone-isolation.md), #43).
