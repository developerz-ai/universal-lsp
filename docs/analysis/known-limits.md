# Known limits of name resolution

What the reviews of the name rules (#247, tracked in #256) found and what is
still open, each with the reason it stays. The limits fixed are tested in
`tests/analysis/known_limits_test.cpp`, each by a test named for it, and are
not listed here. A test named below pins what happens today; it fails the day
the behaviour changes, so that change updates it and this page.

## Answers that are right, with a definition too many

- **C#: a record parameter with a base class is a definition of the record
  even when a base has the property.** `record Item(int Id) : Base(Id)` has an
  `Id`: its own, or `Base`'s when `Base` (or a base of it) has an accessible
  instance one. Which `Base` that is depends on namespaces, `using` aliases and
  other files, so extraction never decides it: any parameter of a record with a
  base class (`: Base(...)`) keeps `Item.Id`, marked `handed`
  (`extract/csharp_records.cpp`); the resolver binds `Base` as C# does and asks
  it first (`Lookup::find_member`), so an edge goes to `Base.Id` when that is
  public, protected or internal, and to `Item.Id` otherwise. The definition
  itself stays: the outline, `search` and `relations Item` list `Item.Id` beside
  the base's. Dropping it would need the facts of one file to change with
  another's, which per-file caching rules out. A bare `: Base` (no arguments) may
  name an interface, so it is not read as a base class. Pinned:
  `ARecordParameterHandedToABaseInAnotherFileIsAskedOfThatBase`,
  `resolve_csharp_records_test.cpp`.

- **Python: an attribute that a class with a base assigns is a definition of that class even when
  the base declares it.** `self.side = 1` in `class Cube(Box)` keeps `Cube.side`, marked `handed`
  (`extract/collector_attributes.cpp`), for the same reason: `Box` may be in another file. The
  resolver asks `Box` first (`Lookup::find_member`): where its body has `side`, as a value, a type, a
  property or a method, every use goes there, and the outline and `search` list `Cube.side` beside
  it, which has none. 15 of the 803 definitions of fastapi are such. With a type
  (`self.side: int = 1`) it is `Cube`'s own, and so is one that Python renames (`self.__side`).
- **Python and Ruby: an attribute that a class and its base both assign is two.** `self.side = 1` in
  `Box` and in `Cube(Box)` is `Box.side` and `Cube.side`, as `@side` is, though an object has one: who
  asks where a `Cube` has it from is led to the assignment in `Cube`. No use in `Cube` is proven to be
  one of `Box.side` then, nor one in a class that assigns it below a base that is not indexed. In
  Python a rename of either writes both, and `impact` of `Box.side` reaches who reads `Cube`'s
  (`indexer::attribute_above`). `side = 1` in the body of both classes is renamed so too
  (`index/name_kin.hpp`), and `impact` does not reach it. Not so for two bases that both assign it
  below no class that does, or for a mixin that only reads it: a rename does not tell of those.
  Pinned: `PythonAttributes`, `LspRenameSymmetry`, `EngineMcpGivenAnew`.
- **Python: with more attributes known, more uses are guesses.** `box.side`, where nothing says what
  `box` is, may be any `side` there is. On django the guessed reads and writes of a field went from
  93,145 in 1.4.0 to 124,192, beside 6,583 more proven edges. `relations`, `impact` and `explore`
  follow proven edges first: asked of 60 symbols that both versions have, each gave as many lines as
  before to within 1%. `affected` lists tests that only may depend on a change too: of a line in each
  of 120 functions it listed as many as before, but for 114 of them that was every test file there is
  in 1.4.0 already, so this says little; `--sure` gave the same number for all 120 (2026-12-28).
- **Python: a rename from the setter of a property leaves `@depth.setter` as it is**, and one from the
  property writes both. Pinned as wrong: `LspRenameSymmetry`.
- **Ruby: an instance variable is not renamed.** `attr_reader :side` and its like read `@side` by
  another name, which no edge says. An editor's rename refuses, and so does the MCP tool.

- **C++: which of two functions an argument's type picks is not worked out.** `g(b)` with a `g` in
  view and one in the namespace of `b`'s type has two candidates. So has a call that is given what
  nobody tells the type of (`g(x.y)`), where another namespace has a `g` that takes as many.
- **C++: one conversion spelled two ways is two.** `operator string() const;` in the class and
  `Till::operator std::string() const` outside it are not joined, nor are `const char*` and
  `char const*`: the name of a conversion is the type as it is written.
- **C++: a member that a macro makes is not seen.** Beside gmock's
  `MOCK_METHOD(std::streamsize, xsputn, (const void*, std::streamsize))`, a call of `xsputn`
  is taken for the overload that is written out (`fmt`, `test/ostream-test.cc:146`). So is
  the name in the macro itself, which declares the other one: a wrong edge of its own (`:143`).
  Pinned: `PinnedAMemberAMacroMakesIsNotSeen`, `resolve_cpp_overloads_test.cpp`.
- **C++: a declaration and its definition stay two where both write a path, and not the same**
  (`shop::Row`, `app::shop::Row`; an alias of a namespace that a header makes), where one writes an
  alias of the type (`using Text = std::string_view;`), and where a macro stands in one alone.
  Every use is a candidate of both then: 89 of 3 300 pairs of this repository, 23 of them in one
  third-party header.
- **C++: a base that an initializer calls by another name than the class's head is not followed.**
  `struct Low : Till { Low() : Base(1) {} };` of `using Base = Till;` has no edge from there. A rename
  of `Base` asks about the line. Pinned: `AnInitializerOfAnotherNameSaysNothingOfAType`,
  `resolve_cpp_class_names_test.cpp`.
- **C++: a member with a `const` twin is a candidate.** Of `Row& row();` and
  `const Row& row() const;` the object's own `const` decides, and a type here is kept without
  it (`extract/cpp_types.hpp`). A question about both, as one by the name is, has the use as proven
  ([`any of its 2`](../engine/mcp.md#one-use-several-definitions)); about one of them, by its handle or
  in a diff, it is a guess. It is the most frequent reason for one in application code:
  1 802 of 88 286 references of one repository of 90 000 lines, 41 of `fmt`'s 24 004.
- **C and C++: what `#include "commands.def"` brings is a candidate of what it names.** A file that
  no plugin claims is read in the language of the file that includes it, but on its own: which
  names the includer has read before that line is not asked, so `{"get", getCommand}` in it is
  no proof. Not read: one that only `#include <x.def>` names, and one there are two of where
  the includer is not beside it; of several in a row inside one `{ }`, only the last. One that
  comes when its includer was read by an earlier daemon waits until that file changes, and one
  that is no longer included stays until the index is rebuilt.
- **C and C++: `int n UNUSED;` is a variable `UNUSED`**, and `n` has no use: a bare word in
  capitals behind a variable reads as the name in `constexpr size_t LIMIT = 4;` does. One with
  arguments is seen (`int n GUARDED_BY(mu);`), and so is one behind a function's parameters.
  One in redis, neovim and godot together. Pinned:
  `PinnedABareMacroBehindAVariableIsTakenForIt`, `resolve_c_misread_test.cpp`.
- **C and C++: a function that two programs have, by what no `#include` says.** Two bodies are joined
  to no declaration, so `relations` and `impact` of the one in the header do not lead on to the code.
  A rename takes the code whose file includes the header for certain (`EngineMcpCodeHalves`); one that
  declares it for itself, or includes it by a name that two headers have, is left behind.
- **C++: a `.h` is read as C until something in it can be nothing else** (`content_markers` in
  `plugins/cpp/plugin.lua`). `struct Till { int open(int n); };` alone is not: its method is a
  field of no known type, and a rename of `Till::open` asks about each use. `virtual int`, a
  `const` behind the parameters, `= default` or a reference in the file is enough. `noexcept` and
  `override` are not: a header may define them away for C. With `[languages]` in `ulsp.toml` a
  repository says that its `.h` are C++.
- **C++: a name between `LIB_BEGIN` and `LIB_END` is called without its `lib::`**, in every
  answer. `lib::f()` finds it; a bare `f()` in a file outside `lib` does too, as if it were in no
  namespace.
  The macros are not seen in a `.h` that shows no other C++ and so is read as C, nor is one with
  no `_` in its name (`LIBEND`) above another in capitals.
- **Java, Kotlin: a field an unindexed base may declare is not seen.**
  `Repo.create()` names the class `Repo` only where no variable `Repo` is in scope.
  Locals, fields, indexed bases and Java static imports are checked
  (`resolve/variable_receivers.cpp`); a base outside the index, or a Java
  `import static lib.Holder.*` of one, may declare a field `Repo` nothing here can
  see, and the call is still read as the class's.
  Pinned: `PinnedAFieldAnExternalBaseMayDeclareIsNotSeen`.
- **Some types written by a path give guesses.** `s.run()` after `Outer.Inner s` or `p1.Base s` is
  certain. After `Outer<String>.Inner s` it is not, nor after Swift's `Module.Kit`: no module has a
  name there. Two nested types of one qualified name in a file (the parts of a partial class, two
  local classes of one method) are told apart by nothing. Pinned: `TypesWhereWritten`,
  `PackagePaths`.
- **Kotlin: what some lambdas run on is not told**, and an extension called bare in one is a guess
  where only that object could have it. A block whose object is a type parameter (`install(Plugin)
  { }`, whose function takes `B.() -> Unit`), or that `with`, `run` or `apply` gives a value of no
  known type: a name that is a member of some class is a guess there, whatever it means outside the
  block. One that a constructor or a property is called with; one written between the brackets,
  `box({ put() })`: a member of that object which is called there and is no extension has no edge.
  Nor does the infix `a has b` say the type of `a`: of a visible `infix fun Byte.has`, a use on an
  `Int` is taken for one. Pinned: `KotlinReceivers.PinnedSomeBlocksDoNotSayWhatTheyRunOn`.
- **Kotlin: an extension on a library's type is rarely certain**, nor is one on a class here that is
  built on such a type (`class Box : Closeable`). What the library has is not here:
  `file.delete()` may be Java's own, a call with an argument may mean `String.startsWith()`, and that
  a `String` is a `CharSequence` nothing says. Such a call is listed as the only one of its name in scope
  ([the rule](README.md#kotlin-library-extensions)). One on a `String` is taken for the language's own
  beside `import vendor.*`, though a `String` that `vendor` had would come first. A companion with a name of its own is not told
  in an import: `shop.Url.Factory.of`.
- **Swift: the module of a file is not told** in an Xcode project with no `Package.swift`, nor for
  a target whose manifest makes the path of anything but one string, or the list after `exclude:` or
  `sources:` of anything but strings. The names of such files are the whole workspace's: the only one
  is a guess. Of two targets of one name, by an `#if`, a list of one is taken for both.
- **Kotlin: a package in two modules.** With no import a name of the package in another Gradle
  module is the only one of its name, or a guess: which module is built on which is not read.

- **TypeScript and Rust: a member of a call's result can be a guess where the class stands below
  the use.** `const u = Circle.unit(); u.save()`, then `class Circle` with a `static unit()` that
  returns `new Circle(1)` and does not say so: the engine asks for `save` before it has read
  `Circle`, and gives up. With `Circle` above, the same call is certain. It is never certain for
  another class's. Pinned: `DeclarationOrder`, `known()`.
- **TypeScript and JavaScript: a member of a class written in a callback is a guess through a
  variable**: `t.shut()` of `t: Fake`, where `describe(() => { class Fake { shut() {} } })` has the
  class. It is a guess of the right one; `new Fake().shut()` is certain. Pinned: `BlockItems`.
- **TypeScript: a file whose one export is `export {}` is read as a script**, so its names are
  candidates in every file that writes them and imports nothing of the name.
- **TypeScript: a type outside of an `interface` and a `type` can be lost at a generic signature**, one
  that begins its line with no `;` before it: `const on: { (a: A): B` and `<T>(a: T): T }` behind it.
  The grammar ends no member there. In those two it is read; elsewhere the line may be a call.
- **TypeScript: `import("./a").Item<T>` and `import("./a").Item["name"]` are not in the grammar.**
  What stands behind them on the line may be lost. `import("./a").Item[]` is read
  (`parse/ts_unread.hpp`).
- **Scala, Dart, Haskell, Perl, Julia and Erlang: a name written behind its package, module or
  prefix often has no edge.** Scala's `val f: p1.Base` (`extends p1.Base` has one), Dart's `p1.Base` after
  `import 'base.dart' as p1`, Haskell's `P1.Base.top`, Julia's `x::P1.Base`, Erlang's
  `fun base:top/0`. The use is listed as unexplained, never as none, and a rename refuses. Java,
  Kotlin, C#, PHP, Swift, Go, Rust, Python, TypeScript, C++, Ruby and Elixir have the edge, but
  for a few forms that are unexplained: TypeScript's `import('./base').Base`, Elixir's
  `P1.Base.t()`. Pinned: `QualifiedUses`.
- **Erlang, Perl, OCaml: a call on a module or an object is a guess** among the functions of that
  name: `cache:get(K)`, `$file->shut()`, `file#shut`. On the file's own module, and on `$self`, it is
  certain. Erlang's `count(1)` is a guess too where a type is called `count`. Pinned:
  `CallsElsewhere`.
- **Java and Kotlin see each other's classes as class files, but for some names.** What each sees is
  in [README.md](README.md#languages-that-share-packages). No edge, and the use is listed as
  unexplained:
  - what an annotation renames: `@JvmName("other") fun top()`, `@get:JvmName("size")`. Only
    `@file:JvmName` is resolved. Pinned: `AccessorUses`;
  - a companion with a name of its own: `Kay.Factory.make()`. `Kay.Companion.make()` and
    `Kay.make()` are resolved.

  Not looked for at all: an accessor where no Java or Kotlin is, `getSize` in Groovy, XML or a
  template.

  A guess, never certain: an accessor on a value whose type is not told, and in Kotlin `jay.size`
  where Java has a protected field and a getter of the name, for only a class built on it sees the
  field. A completion after a value of the other language lists its members by their own names.
  A name both have often (`close`, `toString`) passes the cap of 32 candidates sooner than in one
  language, and then an untyped use of it has no edge and is unexplained.
  Scala is not of the family: its package clause is a definition in its plugin. Pinned:
  `SharedPackages`.
- **Java, C#, Kotlin, Swift: a name that means two types in one file gives guesses.** Where
  `class Spec extends Base` writes `Kit` for `Base.Kit`, and the class beside it writes `Kit` for the
  package's, Tier 3 has one type for both, and a member of a value of either is a guess. It is certain
  where every place in the file that writes the name means one type by it
  ([the rule](README.md#where-a-type-is-written)). Of a name written in more than sixteen classes with
  bases, or namespaces of C#, the places are not listed: it is a guess where the workspace has another
  type of that name and one of them is in a class, and in a C# file of several namespaces. In a file
  of no Swift package the types of a class that another file declares are guesses, in its extension
  too. Pinned: `TypesWhereWritten`, `NestedTypes`.
- **Java, Kotlin: a type that an object without a class takes from its base is not seen.** In the body
  of `new Base() { }` and of `object : Base() { }`, `Kit` means `Base.Kit`; here it is the `Kit` that
  the class around it sees, and the reference to it is certain and wrong where both exist, in Kotlin
  a call on a value of it as well. Pinned: `PinnedTheyAreNotSeenInItsBody`.
- **Java, Scala: what an object without a class inherits is not seen.** In `new Base() { void go() {
  hit(); } }` a bare `hit()` is taken for the one of the class around, for certain, where that has one
  too. So it is in a class with a name, and in Kotlin, C# and Swift, whose base is a library's: what
  that has nothing here says. Pinned: `InheritedScopes`.
- **PHP: `$user->posts` is a guess of the method `posts()`** but on what is built on Laravel's Eloquent
  `Model`, by its whole name, here or in the library, and in its collections: their `__get` runs the
  method of the name. A class or a trait here that stands in front of it with a `__get` of its own
  makes it a guess, also where that calls `parent::__get($name)`: what one does no declaration says.
  So does a stub of `Model` or of a collection here that has none. In a trait `$this->posts` is one
  always, for a class that uses it may declare the property. Not seen is the `__get` of a library's
  trait (`use Lib\Magic;`). Pinned: `PhpMagic`.
- **Swift: two methods whose labels are the same are told apart by nothing.** `big.open("x")` is a
  guess where `Big` has `open(_: Int)` and its base, or an extension, `open(_: String)`: types are not
  compared. So is a call that leaves out what only one of the two has a default for, one of a
  method whose parameters take more than 512 bytes to write, and `Till.open(n)` of a `Till` with an
  `open(_:)` and an `open(at:)`: that may be the method of the value `n`, whose arguments come later. `self.init(by: 1)` has no edge. Pinned:
  `SwiftLabels`, `PassedOver`, `EngineMcpPassedOver`.
- **TypeScript, JavaScript: `this` in a member without a name is of either side.** `[Symbol.iterator]()
  { this.open(); }` is of an instance and `static { this.open(); }` of the class, and the index has
  neither. Where a class has an `open` on each side, or inherits one, both are guesses; where one side
  alone has it the call is certain. Pinned: `MemberSides`.
- **Swift: an extension does not know the type parameters of its type.** With `struct Box<T>`, the `T` in
  `extension Box { func run(s: T) }` is taken for a class `T` of the module where there is one, and a
  call on `s` is certain and wrong. Pinned: `TypesWhereWritten`.
- **Ruby: a method that another file defines again is the one of its own file.** With `def status`
  in `class C` of `c.rb` and again in `patch.rb`, a bare `status` in `c.rb` is certain for the first,
  though Ruby runs the one loaded last: two programs of one repository have a class of one name as
  often as one patches the other. Pinned in `resolve_ruby_mixins_test.cpp`. A _module_ that another
  file mixes in (`class C; prepend P; end`, `C.prepend(P)`, `C.extend(P)`) makes both candidates.
- **Ruby: a constant that a gem's superclass holds is taken for the application's.** Beside
  app/models/query.rb, `Query` in a model is `ActiveRecord::AttributeMethods::Query`, which
  `ActiveRecord::Base` includes; ulsp says it is the application's. What a gem's classes hold is not
  known, and every model has one above it. Inside a `module` that a gem of the Gemfile or a gemspec
  is called after, the same is a guess. A gem that defines a module it is not called after
  (`gem "rubyzip"`, `Zip`) is not told from the application's own.
- **Ruby: `Rails.autoloaders.main.collapse`, `.ignore` and `push_dir` with a `namespace:` are not
  read.** Below a collapsed directory a constant is not at the place its name spells, and is certain
  only where it is the one of its name.
- **Rails: an association `through:` another, a `polymorphic:` one and `delegated_type` have no
  edge to a class**; one in a concern is a guess, whoever includes it. English plurals are Active
  Support's own (`plugins/ruby/plugin.lua`): what an initializer adds with `inflect.irregular` is
  not read, and such an association has no edge most likely.
  **What calls one is known in its model alone**: `lines.sum` in a method of `Order` uses a `Line`,
  `order.lines` elsewhere is no use that `impact` or `affected --sure` tells, nor is one in a model
  with an `Admin::User` by its `class_name:`, for a `User` it may have too. Both say which classes have
  such an association. Pinned: `AssociationUsers`.

- **What a string defines is used in that string alone** (`<<~RUBY`, `R"cpp(...)cpp"`,
  ``gql`...` ``): `class_eval <<~RUBY` does define methods of the class, and a fragment of GraphQL may
  be used by the template of another file. Neither has an edge; the text that calls such a method is
  an unexplained use of any other of the name. Two strings of one file are two programs, but for the
  templates of one tag, which are one. In a string of C or C++, or of another language than its file,
  only a name without a receiver is looked up.
- **Ruby: a method of an example group is used in that group alone.** A `def`, a `let` or a
  `subject` in `describe` and `context` is what a bare call there means, the innermost first, and no
  other file has an edge to it. Shared examples run with what includes them: a name in one is an
  unexplained use of such a method, and one of a `shared_context` has no edge from the groups that
  include it. A helper of a group has two candidates where a nested group has another `let` of a
  name. A Rake `namespace` is no such group, as Ruby has it: its `def` is one of the whole file.
- **Ruby: `described_class` is the constant of the nearest `describe` or `context` that has one**,
  and a `subject` that the file does not define an instance of it. A `let` or a `subject` has a type
  where its block ends in `Till.new`, or in what one factory makes, `create(:till)`.
- **Ruby: a factory of FactoryBot or Fabrication is what a symbol names.** `create(:till)` in a test
  is a use of `factory :till`, whoever defines `create`, and gives a Till of the top level, or what
  `class:`, `parent:` or the factory around it says. A string is as good where the library is called
  by its name, `FactoryBot.create("till")`. No factory is read out of any other string or a variable
  (`create("till")`, `create(kind)`), no class out of `class: :till`, no trait and no sequence. With
  two factories of a name each is a candidate, and in a file that is no test's
  (`db/seeds.rb`) every one. `create(:till)` in a file without a test has no type, nor has the
  instance where the capitals are an initializer's (`HTTPRequest`). A rename of a factory whose name
  says its class stops there, and one of a factory that is used by an alias. Pinned: `RubyFactories`.
- **Ruby: `x.total` is no candidate for a private `total`**, where `private` is said in the body of
  its class. Not read: one said in a condition or a block (`included do`), `private(*NAMES)`, and
  `private_class_method`; nor a `public :total` in another file.
- **Ruby: a member of a `Struct` has a reader alone.** `point.x = 1` has no edge.
- **Ruby: a block keeps `self`, unless a method of the project that has its name hands it to
  `instance_eval` or its like** (`extract/ruby_rebinds.hpp`). `get "/"` in `routes.draw do` is then
  a guess. With a `draw` that only a gem has, it is a certain call of the `get` around it. So is
  one in a `def` of a class without a name, `Class.new do def show; get 1; end; end`. Pinned:
  `RubyDsl`.

## TypeScript: certain and wrong

Found by asking TypeScript's own checker about four projects
([the count](../engine/real-projects.md#typescripts-own-checker)): what is left of it. Each names the
suite that pins it.

- **What is declared for all files is certain in one project alone**: that of the nearest
  `tsconfig.json` that takes the file, by its `files`, `include` and `exclude` (without an `exclude` its
  `outDir` and `declarationDir` are left out), and without one that of
  the nearest `package.json`. What another project declares is a guess, also where the program has it by
  an import of that one (`import "@app/till"`), by `references` or by a `tsconfig.test.json`: none of
  those is read. A member of `window` that two parts of `Window` have is a guess, and `globalThis.x`,
  `self.x` and a global `var` on `window` are not followed. What a script says is there,
  `declare const window: Desk`, `declare const NAME: string`, is certain in its own file and a guess in
  every other. Pinned: `GlobalTypes`, `ProjectConfig`, `DeclaredConstants`.
- **A tsconfig by another name is not read.** The config of a directory is its `tsconfig.json` or
  `jsconfig.json`, the first where it has both. `extends` is followed to the one of them that it names,
  so not to `./tsconfig.base.json` or to a package's, and `references` not at all. `paths` that stand there alone
  are unknown, and an import of `@/till` then leads nowhere. A move of the file names such an import
  and stops ([mcp.md](../engine/mcp.md#moving-a-file)). `files`, `include` or `exclude` that stand there
  alone are taken for unsaid, so the project is all below its `tsconfig.json`: of the 70 configs in
  four large projects that extend one by another name none extends one that says any. Pinned:
  `ProjectConfig`.
- **A type guard makes a guess, it does not narrow.** Behind `if (!desk.hasTill()) return;`, with
  `hasTill(): this is OpenDesk`, behind a call of `isOpen(desk)`, with `d is OpenDesk`, and behind
  `desk instanceof OpenDesk`, `desk.till()` is of `Desk` or of `OpenDesk` where that declares it
  again, in the whole rest of the function and in its `else`: the flow is not read. Of a call's
  argument and of `instanceof` it is not kept which value was checked, so it holds for every `Desk`
  there. A callback without a name is no function of its own here: a check in ``test(`opens ${name}`, ...)``
  holds for the rest of the file. An object that is written out, `{ till: 1 }`, is none that was
  checked. And where `OpenDesk` has the shape of a `Desk` and does not say that it extends one, `till`
  stays the one of `Desk`, certain and wrong. So it does for a value that is taken over,
  `const open = isOpen(desk) ? desk : other`, and for `typeof`, `in` and a compared `kind`. More than
  64 checks in one function: every member of a value there is a guess. Pinned: `TypeGuards`.
- **A class that extends a constant** has a base that is not known, and what it inherits is a guess:
  `const Base = mixin(Till)`, `const Base = Till`. Where the constant's type is written and an
  interface has its name, `declare const Row: { new (): Row }`, that interface is the base, by
  convention: the type's `new` is not read. Of 2,735 such constants in vscode, bun and TypeScript's own
  tests and library 2,707 make what is called so; the others are what a test is about, `Array` and
  bun's `CString`, which makes a `string`. A constant of a plain type, `const Row: number`, makes
  nothing. Pinned: `DeclaredConstants`.
- **What `new Till()` makes beside an interface of that name**: where a function or a callback has its
  own `interface Till {}` and the class is imported, `till.open()` after `const till = new Till()` is a
  guess: the type is looked up by its name, and that is the interface's there. Pinned: `BlockItems`.
- **`export = Kit` with an `interface Kit` beside a `const Kit`** hands on both, and only the use of the
  constant is known: the facts do not tell it from `wrap(Kit)`, as they do `export { Kit }` and `export
  default Kit`. Pinned: `Meanings`, `resolve_meanings_test.cpp`.

## Bases

- **A member more than 64 classes up is a guess** (`kDeepestBase`, `resolve/asked.hpp`). Each
  class is asked once however many ways lead to it, so depth costs no work; the number bounds the
  stack a lookup stands on. Tested: `AChainNobodyWritesEndsInAGuess`,
  `resolve_deep_bases_test.cpp`.

- **A base that is computed is not seen**: Python's `class A(make_base(B))` and
  `class A(*bases)`, a mixin applied by a call in JavaScript, `type("A", (B,), {})`. `super().f()`
  in such a class is a guess; behind another base that is written out, the other's. The variable in
  `Base = make_base(B)` is read by each `class A(Base)`, and is no base of it. A rename of a method of
  `B` asks about those of `A` all the same (`index/base_names.hpp`), but not where the class's own
  head has the call, `class A(make_base(B))`, nor for PHP's `class_alias()`.
- **A Ruby class that a subclass declares anew** (`Files::Error`, `Yours::Error`): a rename of the one
  asks about `self.class::Error`, which may read either, and does not name the other declaration.

## What overrides what

Where no `overrides` edge is made, `impact` of the base's method does not reach the other one, and
a rename of one neither takes the other along nor refuses for it:

- **A method that a class inherits implements no interface.** `class Fake : Base, IPort` with
  `Step` in Base: Base's `Step` runs for `port.Step()`, and Base names no `IPort`. The same of a Go
  type that gets a method from an embedded one, and of a mixin of Scala. A module of Ruby and a
  trait of PHP have one: over the method of the class that some class of the workspace has beside
  them (`resolve/overrides_mixed.cpp`). In Python any class may be such a mixin, and to ask for
  each who takes it in would read 2% of the project's files at every change: there is no edge, and
  `relations` of the mixin's method says whose users may call it (`indexer::overridden_beside`).
  PHP resolution inspects at most 256 inclusion rows per trait and visits at most 64 distinct
  traits, including the starting trait. Crossing either bound, directly or in a nested branch,
  marks the walk over budget and adds none of its edges.
  The engine's beside query goes through every type below and above the method's owner, not just
  trait users, up to 65,536 distinct ones (`kMostBeside`). That query is incomplete if it crosses
  its bound or finds competing PHP methods in an owner, and then a rename is refused. Neither
  walk returns an order-selected prefix; independently recorded edges remain, and an incomplete
  beside query does not prove dead code.
  Pinned: `MixinOverrides`, `AMethodOfAMixinNamesTheCallersOfTheOneItRunsInsteadOf`.
- **An object without a class has none**: a Java anonymous class, Kotlin's `object : Port { }`, a
  lambda for an interface of one method. In TypeScript and JavaScript an object literal has one
  where its type is written: on the variable, on the result, behind `satisfies`, for the parameter
  it is given to, for a field or an element of any of these. None where a call infers it
  (`make({ step() {} })` of `make<T>(port: T)`), or where the type comes from a package. A rename
  of a method of such an object, or of one it may implement, refuses. Pinned: `LiteralOverrides`,
  `NameObjects`.
- **A Swift type that conforms in an extension in another file** (`extension Fake: Port {}`): only
  what names the protocol in the type's own file counts.
- **A C# class or base in `partial` parts, and a type parameter's method** (`Save(T)` and
  `Save(User)` without `override`) are guesses. Which `T` stands for what is not worked out.
- **PHP's names in another case** (`function STEP()`), about which a rename asks, a Go interface among more than 256 that ask
  for the method, and Dart's `_name` across the files of one library.

A base that is not indexed and may declare the method stops a rename that would be right, too: of
390 methods of four Python packages, 11 were stopped by one and 6 of these wrongly, 4 for
`Exception` (2026-12-25; Python alone, and 11 cases are few). `allow_heuristic` goes past it.

## What several files open

A container that several files open is one symbol to a question by its name
([what is one](../engine/mcp.md#naming-a-symbol)). Left refused, though a reader may see one:

- **A type or a namespace of two packages**, also where one depends on the other: a Rails engine
  that opens the app's module, a C# namespace of two projects. Only the files that mark a package
  are read, not what it depends on.
- **A Perl `package`**: every script's is `main`. **A CSS class**: a page has all its sheets, but
  a CSS module's class is its file's alone.
- **Kotlin's `expect class` with an `actual typealias`**: two kinds.
- **Competing Kotlin `expect` declarations**: after visibility and source-root filtering, exact
  signatures outrank possible matches. Only a unique exact match makes a certain override edge.
  Tied exact matches, or all possible matches when there is no exact one, are heuristic. If that
  best tier exceeds the 32-candidate budget, none of its edges are added. Path and row order never
  pick a winner.

Answered as one, and may be two: Ruby classes of one name in two scripts of one package that share
no method and name no two bases; a C++ project whose build files are not indexed. The answer lists
every place, so that is seen.

A use of such a container is proven where something says that its places are of one program: a
project file, a gem, a Rails application, a `require` of the one by the other. In a bare directory of
Ruby scripts, or of TypeScript files that import nothing, it is a guess.

## What has no edge

`relations`, `symbol` and `explore` list these as `unexplained`, beside proven callers too, and
`affected` follows them. `impact` looks for them in test files alone, and says so.

- **TypeScript: a callback's parameter that only the call decides.** `c` of
  `app.get("/", (c) => c.req.header("x"))` is what `get` says it calls the function with. Of several
  signatures each that the call may mean has a say
  ([which](#typescript-several-signatures)), here by what is written alone: where two of them say
  two things, or one says nothing that a name says, `c` has no type. So has `x` of `each(rows, (x) => x.id)` where `each<T>` is what the call makes of it,
  that of a function given behind a spread argument, one whose type is a member's in the list itself
  (`(cb: (x: Row["owner"]) => void)`), and one written for a union of the same file by its name (`type H = A | B; const h: H = (c) => ..`).
  In JavaScript nothing says what a function is called with. Pinned: `Callbacks`, `Handed`.
- **Ruby: a `delegate` whose object has no known type is a guess.** `delegate :total, to: :cart` is a
  proven call of `Cart#total` where `belongs_to :cart`, `has_one :cart`, an instance variable or a
  method with one result says what `cart` is; behind an `attr_reader`, in a module, or `to: "cart.items"`
  it is a candidate of each `total`. `delegate_missing_to`, a list of names that is put together
  (`delegate(*NAMES, to: :cart)`) and `SimpleDelegator` name no method, and have no edge. What an
  association gives is known in the file of its model alone: `order.cart.total` elsewhere is a guess.
- **A job that is enqueued by a value is a guess, and by its name as text nothing.**
  `job.perform_later` with nothing to say what `job` is has an edge to each `perform`, where there are
  up to 32, and is `unexplained` for each where there are more.
  `Sidekiq::Client.push("class" => "SyncJob")` or a line of its settings file has none. The `enqueue` of
  Delayed Job and Laravel's `dispatch($job)` make no guess either, for much else is called so.
- **Frameworks whose jobs have no edge**: Laravel's listeners (`OrderPaid::dispatch()` calls no
  `handle`: which listener hears it is a map), Celery's `.s()` and `.si()` (a use of the task, no
  call), Oban's `new/1 |> Oban.insert()`, `GenServer.cast` and its `handle_cast`, Hangfire's lambdas.
  Python's `Thread(target=f)` is a use of `f`. Java's `executor.submit(task)` runs the `run` or the
  `call` of an interface that the JDK has, which is not indexed.

- **pytest: a fixture that a plugin brings is a guess.** `pytest_plugins`, `-p` and a package's
  entry points are not read, so a parameter that no `conftest.py`, class or import explains is a
  candidate of each fixture of its name outside of test files. A name put together at run time
  (`getfixturevalue(kind + "_store")`) is seen by nobody.
- **What an operator, a conversion or a destructor is run by has no edge**, in any language: `a + b`,
  `till[0]`, `if (till)`, the end of a scope. Whose it is, the types of both sides decide, and which of
  them a base or another file has. The definition is found by its name and has what its body uses; the
  answer about its uses says that nothing looked for them
  ([mcp.md](../engine/mcp.md#what-a-zero-says)). C++'s `a.operator==(b)` has none either, but writes
  the name: it is `unexplained`.
- **`map` with `mode: unreferenced` lists what two languages run without its name**: OCaml's
  `let ( <+> )` and R's `` `%+%` ``. Their plugins do not mark them (`@definition.implicit`).
  TypeScript's `[Symbol.iterator]()` and R's `"+.money" <- function` are no definitions.
- **A `main` that no program starts with is refused to a rename as one that does** where the text says
  neither: Zig's `pub fn main` of a file that another one imports and calls. Which file is the root of
  a program only `build.zig` or the command line says, and that is not read. The same is so of Dart's
  `main` and of a static `main()` in an `extension` of Swift.
- **A name that a framework calls is renamed as any other**, but for those that a rename knows and
  refuses ([mcp.md](../engine/mcp.md), "What no list of uses shows"): `_ready` of Godot and not
  `_process`, two callbacks of a GenServer and none of another behaviour, `description` of a Swift type
  with a base and no other property that a protocol asks for. Of Go's interfaces only those are asked
  about that the library looks for in a value of any type (`receivers.contracts`): where `io.Closer` is
  what a function takes, the compiler tells.
- **JavaScript with Flow types that TypeScript does not have can lose what stands around them.** Such a
  file is read with the TSX grammar, which knows most of Flow. At `?any` or `?() => ?Item` it goes on
  where it can: in React's `ReactSymbols.js` one exported constant behind such a function is missing.
  9 of React's 7,103 files have fewer symbols so than as plain JavaScript, and all of React has a third more.
- **Swift: a file that declares `func ...` or `func ..<` can lose what stands around it.** The grammar
  takes the two for a range wherever they stand, never for the name of a function: that one is no
  definition, and the type it is in may be none either. Every other operator is one, `.+` and `√` too.
  Pinned: `ImplicitDefinitions`.
- **C++: the body of a macro the plugin does not know may be in any class.** `MY_TEST(Till, opens)
  { open_till(5); }` gives no edge to a member of that name: it is `unexplained`, and a rename
  refuses. Those of GoogleTest, Catch2, doctest and `BOOST_FIXTURE_TEST_CASE` are known, by the class
  that they name; what a fixture of a template's parameter has is not found.
- **C#: a reference that only an import of a Directory.Build file names is not seen.** What
  `eng/Common.props` adds to every project, imported by `Directory.Build.props`, is not read, and is
  taken to be no `ProjectReference`: else no two projects of `aspnetcore` would be told apart. A type
  of the global namespace that is reached by it alone has no edge, and its uses are unexplained.
- **C#: a use of a shared file's type is a guess where the project names the file behind a
  property**, `<Compile Include="$(SharedSourceRoot)WebEncoders\WebEncoders.cs" />`, and the type is
  in the global namespace. Which directory the property is, is not worked out, not even where one
  file alone ends so: 779 right edges of `aspnetcore` are candidates for it. Pinned:
  `WhereAPathBehindAPropertyLeadsIsAGuess`, `resolve_csharp_kin_test.cpp`.
- **Go: `new(limit)` and `new(limits[i])` read a type.** Go 1.26 takes a value there too
  (`parse/go_new.hpp`): where the text can be nothing else, `new(limit + 1)` or `new(max(a, b))`, it
  is read as one. A package's variable or constant alone between the parentheses is an unexplained
  use. A package that declares a `new` of its own in another file than the call has no edge to it.

- **The head of a block that adds to a type, where no plugin says it is one**: Dart's `extension X on
  Till`, GraphQL's `extend type Till`, Clojure's `extend-type Till`, and C++'s `template <> struct
  Till<int>`. A rename of `Till` is refused and names them. Rust, Swift, Go, Kotlin and Elixir have
  theirs.
- **C from another language is a word, not an edge.** A Swift, Lua or Python file that writes the
  name of a C function is listed as a possible use, and one that writes it for something of its own
  is too, but for what that file or its imports define. Not found: a name the other language makes
  (JNI's `Java_shop_Till_open`, Swift's `NS_SWIFT_NAME`, one put together at run time), a C++ function
  without `extern "C"`, and an Objective-C method, which is found through its class alone. Of Rust's
  `#[no_mangle]`, Zig's `export` and Go's `//export` no plugin says that others see them. Pinned:
  `NameAbroad`.
- **A program in a string is told only by names no sentence has.** `run("stop()")` is no use of
  `stop`, nor `"SELECT ..."` of `SELECT` or `"<h1>"` of `h1`: of 14 such names react, vscode and bun
  have up to 7000 places each. A name right behind an escape (`"\nliveCounts()"`) is missed.
  Pinned: `NameInPrograms`.

## `affected`

- **A test that starts the program or sends a request is not tied to what runs.** For a change that
  reaches a route or `main` (`entry_point`) every test file is listed, until `[affected] outside` of
  `ulsp.toml` says which tests those are ([config.md](../engine/config.md#keys)).
- **A `main` is not followed to who starts it.** The build names the program as it likes
  (`add_executable`, `[[bin]]`, a macro of the project's), so no test's `run("shop")` is tied to it.
  A script is, by the name of its file; one started by a name that is put together
  (`run(f"{kind}_sizes.py")`), from a language or a file no plugin reads (`Procfile`), is missed.
- **What a framework hands to tests is tied to a directory or a suite, not to the tests that use
  it**, and only where the plugin says so (`tests.given`): pytest, RSpec, minitest, ExUnit, Go's
  `TestMain`, Pest. In any other language every test file is listed.
  A pytest fixture is tied to the tests that take it, and a factory to those that name it
  (`create(:till)`); one that nobody here is seen to ask for is not.
- **In a Rails application the list is every test file for nearly any change**, and to bound the
  routes would not shorten it: the uses that are proven and those that are guessed (`x.update` may
  be that of any class) tie each part to every other. Followed to their end, whatever starts from
  outside, they reached 123 of 124 tests of lobsters, 1794 of 1814 of chatwoot, 1143 of 1173 of
  mastodon and all 414 of redmine, from 13 of the 14 models tried (2026-12-27). `--sure` is the short
  list there: for 132 models of the four 5,170 tests in all. It was 25,397 while who names a model
  was tied to what that has by an association; the whole list is the same.
- **A lockfile, `package.json` and a CI workflow are tied to no code**: every test file is listed.
- **A Ruby or Python test that nothing but its name calls one is not listed** outside of the paths of
  tests: a `def test_it` in `checks/till.rb` whose class is `TillCheck < Base`. A class with `Test`,
  `Spec` or `Case` in its name or its superclass's is one of tests (Python: called `Test...`, or
  built on something).
- **A class that stands alone is had by who names it**, so a guess at its method (`x.call`) lists no
  test that does not reach that name. Not found is a test that has an instance by a name put together
  (`getattr(module, "T" + kind)`), from a file of another language (a bean in XML) or from saved
  bytes, where nothing else in it names the class, and the class has another, proven use. Every guess
  is still followed for a class with a base, a subclass or a decorator, a method that overrides one,
  an extension, and a Ruby class without an `initialize` (`class String` may be Ruby's). Test:
  `CliAffectedNamed`.
- **What a decorator registers is run by who has the registry**, and the text there has the name the
  decorator says: `{% localize %}` runs `localize_tag`. Neither a string nor a page that writes it is
  a use. `affected` takes those who import the file for all that can run it, and for a file that a
  framework finds by its place every test (`tests.given`, `**/templatetags/*.py`). A registry that
  finds its files by a dotted path in a setting (`"builtins": ["shop.tags"]`) is not known: where
  something imports such a file, a test that only renders a page is not listed. Where nothing but
  tests uses the function or loads its file, nobody knows who starts it, and every test is listed.
- **JSX runs the runtime of a project, and no edge says so.** The compiler imports `jsx` or `jsxDEV`
  by the `jsxImportSource`. `affected` takes every file with an element in it for one that runs a
  `jsx-runtime`, a `jsx-dev-runtime` or a function called `jsx`, `jsxs`, `jsxDEV` or `Fragment` of
  the project; `impact`, `relations` and `--sure` do not know of it. One of another name, set by
  `jsxFactory`, is found by its import. Test: `CliAffectedImplied`.
- **A test that reads a Markdown file is not found when that file changes.** A line on stderr says
  that it was not looked for.
- **Of several definitions that are one name to the language, one that a diff takes away is a change
  of the name, and not gone**: a signature of a TypeScript function, the setter beside Python's
  `@property`, one of two `impl From<..>` of a Rust type. Who used that one alone is a dependent of
  the others. An overload of C++, Java, C#, Kotlin, Scala or Swift may be gone, with all who call the
  name: by their arguments they are not told apart. And what a deleted file defined is not looked for
  where only `[languages]` said what it was written in. Tests: `CliGone`.
- **`impact` and `explore` do not look for the names of what depends on a change**: a test that
  writes the name of a caller, where no edge says what it means, is none of their possible tests.
  `affected` follows it.

## What plain words miss

A question in words (`search`, `explore`) is answered from names, holders, doc comments
and paths. What it cannot find, seen on tokio in 2026-12:

- **What a file says of itself is not indexed.** Rust's `//!`, a Python module's docstring
  and Go's package comment belong to no definition.
- **A header right above the first definition is taken for its doc.** `-- Orders schema.` on
  the line above the first `CREATE TABLE`, `# CI pipeline.` above `name:`: only a blank line,
  a licence or Rust's `//!` tells a comment on the file from one on what follows.
- **Of a doc comment, the first 160 characters are searched** (`doc_head_of`). All of it
  would make django's index 1.3 % larger, and no measured question found more by it.
- **The definition one edge away is named, not shown.** When the best answer calls the one
  asked for, or is the interface it implements, `explore` prints the call or the name, not
  the signature.
- **Another word for the same thing finds nothing** (`start` for `spawn`), unless a comment
  has both. There is no list of synonyms.

## Templates and markup

What a page uses of another language is mostly no edge. `relations`, `symbol` and `rename` list it
as an unexplained use: a class or an id in an attribute or a string, a script's function in
`onclick="go()"`, a method in `{{ user.name }}`. What they cannot see:

- **A class name put together at run time**: `"btn-" + size`, `btn-{{ size }}`.
- **A CSS module's class by its camel-case name**: `styles.cardTitle` for `.card-title`.
- **HEEx: where a `<.card>` comes from.** One of the same module, and `<Layouts.app>` through an
  `alias` in view, are certain edges. What `use ShopWeb, :html` imports or aliases is a macro's:
  such a component is a candidate, or an unexplained use. So is a call in the braces of a `~H`
  (`{fmt(@x)}`), whose Elixir is not read a second time; in a `.heex` file it is.
- **What a view's helper or local is.** `Invoice.total_all` in ERB is a certain edge, as in Ruby.
  `price_label(product)` is an unexplained use: which helpers a view has is Rails' setting, and
  a bare word may be a local its partial is given.
- **A component by its other spelling**: Vue's `<my-widget>` for `MyWidget` (its import is listed),
  Angular's `<app-cart>` for the class whose selector that is.
- **SCSS: a media range with a call in it** (`@media (width < map.get($m, md))`) and a list as an
  argument (`@include fade((opacity, color))`) are parse errors: the names beside them are read.
  Of 691 sheets of six repositories 75 have one of these or another error; with the grammar
  before, which had no `@use ... as`, 457 did. Pinned: `PinnedAMediaRangeWithACallIsAnError`.
  `@import "a", "b"` is one too, the grammar having no list there, but each of the two is an import.
- **Astro and Svelte: a regex with a lone quote or brace in it, behind a parenthesis or a sign of
  arithmetic**: `if (a) /'/.test(b)`, `1 + /}/.exec(a)`. There the `/` is taken to divide and the quote
  to open a string, and what stands behind it in the file may be lost: in the text of an element,
  `<b>- / {all}</b>`, it is no regex. Behind `(`, `=`, `=>`, `,`, `&&`, `?` and their like, and behind
  a word as `return`, a regex is read as one. A `<script>` of either is read by its own grammar, which
  knows.
- **A template no plugin reads**: Haml, Slim, Twig, Handlebars, Razor, JSP, EJS. Such a file is not
  in the index, so "none found in the indexed files" is not about it.
- **A name in a data file**: `handler: src/index.run` in YAML names a function. It is not looked for.
- **A script's function in a string of a program**: `onclick: "go()"` is found in ERB, HEEx, Elixir
  and PHP, not in a `.rb` or `.py` file, and nor is markup in a script's string (Angular's
  `template: "..."`).

## Reads

- **Python: an attribute is declared by an assignment to `self`, or to the `cls` that a method is
  called on.** `self.side = 1`, `self.a, self.b = pair`, `for self.side in all` and `with far() as
  self.side` declare one, at the first in `__init__`, else at the first, and so does `cls.side = 1`
  in a method whose first parameter is `cls` (Django's `setUpTestData`). `setattr(self, "side", 1)`
  and what another object is given (`box.side = 1`, the `cls` of `contribute_to_class(self, cls,
  name)`) declare none.
- **Python: a keyword that fills a field is no use of it.** `Till(limit=3)` leads to the `limit` of
  `Till.__init__`, or of the nearest base's. Where a dataclass, pydantic or an ORM makes the
  constructor out of `limit: int`, it has no edge, and a rename of the field lists the call. One is
  taken to be made where a class's body declares `limit` and that class, or one below it, has a
  decorator or a base that is not here, before the class whose `__init__` it would be. An edge
  is of a function and a name: beside one, an `x.limit` of no known type in the same function would
  count as proven.
- **Python: `self.kind` is the nearest class's `kind`, with a type or without.** With `kind: Kind`
  in a base and `kind = Kind.path` in the class, a method of the class reads the latter, which
  is the one Python finds. Pyright and scip-python go to the base's, the one that says a type.
  Pinned: `PythonAttributes`.
- **JavaScript: a member of a default export that a call gives, of an exported `let` and of
  `require("./store").shared` is a guess.** `import store from './store'` after `export default
  makeStore()`: the facts hold no name for it. After `export default store`, `export default class
  Store {}`, `export default new Store()` or `module.exports = new Store()` it is certain, whatever
  it is imported as. A `let` holds what it was given last. An exported `const` with a proven type is
  certain, by `import` or by `const { shared } = require(...)`. Pinned: `ImportedValues`.
- **A value taken out of a library type has a type where the plugin lists how it is taken**
  (`types.wrappers`): `rows.first().unwrap()`, `for (var row : rows)`, `(await load()).grade()`.
  Unknown: a struct's fields in a pattern (`Row { near, .. }`), an or-pattern, `Err(e)`; what a
  method returns whose own result decides (`map()`, `collect()`, `zip()`); Kotlin's `it` and Swift's `$0`; in TypeScript
  `find()` and `filter()`, which a type guard may make a list of another type.
  Pinned: `LoopElements`, `HandedOn`, `NotHandedOn`.
- **Go: what a channel, a map, a list of structs without a name and a case of a type switch give has a
  type** (`types/go_types.cpp`). Not that of a channel, a map or a list by a name of its own (`type
  Pods []Pod`), of the key of a map, of what an iterator gives (`iter.Seq[Pod]`), of a struct without
  a name that embeds another type, of a variable of another file, or of `x` in `case A, B:`. In
  `s, err := open()` an `s` that the block has keeps the type that it was declared with, and has none
  where nobody told that one. An alias that another file declares (`api.Case`) says no type either.
  Pinned: `GoValues`.
- **Go: a rename of a type takes the field along that a struct has by embedding it**, `Meta:` in
  `api.Pod{..}` and `pod.Meta`, by Go's own rule: what is the fewest structs down is meant
  (`indexer::FileNames::embedded`). It asks where the type before it is not told (the entry above),
  where an import leads to no indexed package, and where a struct on the way embeds one that is not
  here. In a file that names a struct with a field `Meta` of its own, and none that embeds the type, it
  does not ask: the line is left as it is, and told, but for a function that names the type itself. So is
  each `x.Meta` of a type that no struct is seen to embed. In an unsaved document the structs are those of
  the last save. Generated files are not indexed, so they are to be generated anew.
- **Rust: `rows[span]` is taken for one row where `span` is a variable.** Only a range written
  there (`rows[1..]`) is seen to give a part of the list. It matters for a type that has a method
  a slice has too.
- **Elixir: a struct's field is known where its keys are written out.** `defstruct @fields`,
  `defstruct ~w(a b)a`, a quoted key and Ecto's `field :name, :string` define none. Of
  `user.age` and `%{user | age: 1}` the resolver is certain where the same clause says what
  `user` is (`%User{} = user`, `user = %User{}`, `rescue e in Shop.Error`); what a function
  returns has no type, so of any other `user` it is a candidate. The key of a map
  (`%{age: a}`, which a struct matches too), `Map.put(user, :age, 1)` and `raise Shop.Error,
  code: 1` (`exception/1` may read it another way) are no uses: `rename` lists them and
  writes nothing. So it does for a key whose module the file names in more than one way
  (a nested `defmodule Till` beside `alias Shop.Till`). Pinned: `ElixirStructs`,
  `EngineMcpStructKeyDoubt`.
- **Elixir: a name of a module that is put together is not seen.** `Module.concat(Shop, Till)`,
  `:"Elixir.Shop.Till"` and `Till` in a string or a doctest are no uses of `Shop.Till`, a rename does
  not write them, and only the whole name in a string is told. An `alias` that a macro of a library
  brings is not known, nor is one that a macro writes of its arguments: `Till` below it is taken for
  a module of that name. Of `alias Shop.Till, as: Box` the statement is told of, and each use that has
  an edge (`Box.open(1)`); `Box.t()` in a `@spec` is not. Pinned: `EngineMcpModuleRename`, `NameModules`.
- **Elixir: a behaviour that only `use` brings is a guess.** `Fake.step/1` overrides
  `@callback step(x)` for certain where its module says `@behaviour Port`. With `use Port`
  alone, whose macro may say it, the edge is `heuristic`, and with `import Port` or
  `require Port` too, which the facts do not tell from it. A `defmacro` has no edge to the
  `@macrocallback` it answers. Pinned: `ElixirOverrides`.
- **Elixir, Erlang: a call that does not say how many arguments it passes is a guess**, where
  the name has functions that differ in that: `apply(Shop, :load, all)`, `{Shop, :load, [1]}`,
  which something may put more before, an operator of a library (`x ~> load(1)`). Erlang's
  `fun load/2` and `-export([load/2])` are no uses. A call that passes more than 254 is
  a guess as well. Pinned: `FunctionArity`.
- **Elixir: what a rename of a function still asks about.** Its clauses, `@spec` and delegates go
  along; a bare `open(1)` below `import Till` is a candidate, as is a clause under an `if` of the
  module, and `[open: 1]` that no `import`, `defoverridable`, `@compile` or `@dialyzer` holds is
  listed. A `defdelegate` to a module that is not indexed is refused: it would call a name that is
  not there. Pinned: `EngineMcpElixirClauses`, `EngineMcpElixirDoubt`, `SymbolPartsOf`. What it says
  is read off its text: a `to:` or an `as:` in a string of its head is taken for the option.
- **Elixir: an `alias` of the file goes before one that a macro gives.** Below `alias Other.Till`, and
  then a `use Kit` whose `quote` has `alias Shop.Till`, `Till` is taken for `Other.Till`: a rename of
  `Shop.Till` says nothing of it. With the `use` above the `alias` that is right.
- **Lua and Luau: what a module gives is known where its last line returns a name or a module.**
  `return d`, `return setmetatable(d, ..)` and `return require("real")` say whose functions
  `data.go()` means after `local data = require 'a'`. Of a module that returns anything else
  (`return make(d)`, one of two in an `if`) or nothing, each function of a table is a guess, that of the
  table called as the variable is before others. So is it of a module that gives the variable it
  returns a second value (`d = make(d)`, not `d = setmetatable(d, ..)` or `d = d or {}`). A function
  or a value of no table is certain where its file puts it under its own name into the table that it
  returns (`return { go = go }`, `d.go = go`), or is a global of a file whose `_ENV` that is, by a
  statement of its own above it, in no function or `do`, or that calls `module(...)` above it and
  returns nothing.
  Any other is a guess, and so is one given among several (`d.go, d.stop = go, stop`). All 213 such
  uses in neovim and 1,959 in nmap's library are of the certain two. After `if x then return a end`
  and `return b` each function is a guess too, of `a` as of `b`. Of neovim's 863 files one has two
  such tables (`coxpcall.lua`).
- **Lua and Luau: a function that a third file adds to a module's table is certain only where the
  file that calls it requires that one too**, in view of the call. That another module it requires
  does so is not looked at, nor in which function or `if` a `require("more")` stands that binds no
  name: such a call is a guess, as is one of a function that only another table of the name has.
  neovim has neither. Pinned, both: `HandedTables`, `resolve_lua_modules_test.cpp`.
- **Lua and Luau: a `require` that something else calls is no import.** `require("a")` is one wherever
  a value may stand, and `pcall(require, "a")`, but not `xpcall(require, f, "a")`, `local r = require`
  with `r("a")`, `package.loaded["a"]`, or a name that is put together (`require("app." .. name)`). Nor
  is what the module gives known where no `local` has it: of `require("a").open()` and
  `local ok, a = pcall(require, "a")` the file is imported, and `open()` is a guess. A move names each
  such place that writes the module's name. Pinned: `LuaRequires`, `EngineMcpMoveTold`.
- **JavaScript, TypeScript: a `require` that the top level of a file declares or imports is Node's.**
  `const require = createRequire(import.meta.url)` is, and stands in 302 files of five projects; one
  of bun's tests imports such a one. What `function require(x)` or `const require = x => x` gives is
  told from it by nothing that the rules read: `const a = require("./x")` below it imports `./x`. One
  that a function has, or that a `var` in a block of the file may give, is the file's own. Pinned:
  `DestructuredModules`.
- **JavaScript, TypeScript, Zig: a list of modules that is taken apart binds no name.** After
  `const [a, b] = await Promise.all([import("./a"), import("./b")])`, or `[require("./a"), ...]`, both
  files are imported and `b.f()` is a guess, at every `f`; Zig's `const a, const b = .{ @import("a.zig"),
  @import("b.zig") }` imports neither. Pinned: `SeveralModules`.

- **C: a name read through an element of a pointer, through an array field of another file, or
  through another file's typedef of a pointer to a struct with no tag, is a candidate.**
  `rows[1]->n` with `struct row **rows`: which types an index leaves is told of arrays alone.
  `q->v[1].n` with `struct in v[2];` in a header: a definition's type is a name, and an array has
  none; in one file the read is certain, a designator (`{.v[1].n = 3}`) is a candidate there too.
  `r->n` with `typedef struct { int n; } *ref;` in a header: no name leads to the struct. Pinned:
  `WhatNoFactSaysIsAGuess`, `resolve_c_receivers_test.cpp`, and `EveryNameOfADesignatorIsAUse`,
  `resolve_c_doubt_test.cpp`.
- **C++: a member of a struct that is written in place is a guess.** `chan->stream.uv` with
  `union { Proc proc; int uv; } stream;` in `Chan`: what has no name is no type there, and a
  `struct stream` with an `uv` is a candidate as well. In C it is the field's own. So is a member of
  a variable that is called as a class and is of another one (`T box;` beside `struct box`): the
  grammar reads `class API Box;` as such a variable, which means the class. Pinned:
  `AVariableDeclaredWithItsClassIsOfIt`, `resolve_cpp_value_names_test.cpp`.
- **C: a variable that only a macro declares is not known.** In `EACH(it, all) { it->port; }` `it` is
  taken for the variable that the file or a header calls so, wrongly, where there is one. So is the
  `it` of `auto it UNUSED = get();`, where the grammar reads a variable `UNUSED` of a type `it`, and of
  K&R's `static it = get();`, with no type. C23's `auto it = get();` is read (`parse/c_auto.hpp`).
  Pinned: `ANameThatTheFunctionBindsIsNoVariableOfTheFile`, `resolve_c_receivers_test.cpp`.
- **C: a type of a header that no include finds is the one type of the workspace that is called so**,
  for certain, where one header of the name has it: `struct tnfa` of `lib/internal.h` for `#include
  "internal.h"` in `tests/main.c`, with the `-I` in a Makefile. Another library's header of that name,
  with a type of that name, would be taken for it. In redis 1,166 types and 486 fields are known by
  it, of hiredis, Lua and its own modules' API, and each is right by its header. A file with a compile command of its
  own says where it looks: there it is a guess. Pinned: `AHeaderNobodyFoundHasTheTypeThatNoOtherFileHas`,
  `ATypeOfAHeaderThatACompileCommandLeadsElsewhereIsAGuess`.
- **C and C++: a compile command with a response file counts for nothing, its own `-I` neither.**
  `cc -Iinc @flags.rsp` may name more directories in the file, which is not read, so the ones of every
  command are looked in, in the order of `compile_commands.json`. Where another file's `-Ialt` comes first
  and both have a `till.h`, that one is taken, for certain and wrongly. Pinned:
  `ACommandWithAResponseFileIsNotWhole`.
- **C and C++: a header outside of the workspace is not seen where it comes first.** With
  `cc -I/opt/sdk/include -Iinc` and a `till.h` in both, `#include <till.h>` is the one of the SDK, and the
  edge to `inc/till.h` is there all the same, for certain: no file outside is read, and to doubt each include
  that is found behind such a directory would take its edge. A move of the file asks the
  disk, and stops. Pinned: `OfAnIncludeAreNotInADirectoryOutsideOfTheWorkspace`,
  `AHeaderThatACompilerFindsOutsideOfTheWorkspaceFirst`.
- **C: a variable of a header with more blanks behind it than its name is long is not followed.**
  `it    ->port`: the facts have no use of a variable of the function, so an `it` that far in front
  may be another one, `use(it); { void *it; it->port; }`. The field is a guess, or an unexplained
  use; so is that of a chain with blanks inside it, `it . unit->port`. redis and neovim have two
  such uses among 120,000, neither of a variable of a header. Pinned:
  `BlanksAroundADotLeaveTheVariable`, `resolve_c_receivers_test.cpp`.
- **C: a function that has half a block in an `#ifdef` is not read.** neovim's `flush_stream` opens
  an `if` in each branch and closes one: the parser gives up on the function, what is in it stands
  in the file, and a member of its parameter is a guess, from the file.
- **Go, Kotlin, Rust, Swift: past some thirty `else if` in a row a value has no type**, and a method
  called on one there is a guess: a branch opens a scope there, each is read inside of the one in
  front of it, and the walk goes no deeper than `types/walk_limits.hpp` says. In C, C#, Java,
  JavaScript and TypeScript the last branch is read like the first. Pinned:
  `AnElseIfIsNoDeeperThanTheIf`, `types/limits_test.cpp`.

- **A constructor among several that take as many arguments is a candidate.** `super(1)` with
  `Base(int)` and `Base(String)` leads to both, and is proven of the two together (`any of its 2`):
  arguments are counted (Java, C#, Kotlin), their types are not read. Pinned: `OverloadsOfOneArityStayCandidates`, `resolve_constructors_test.cpp`.
- **Java, Kotlin, C#, Scala: a call that fits none of a class's methods is a guess.** After
  `load(int)` became `load(int, int)`, the callers that still pass one are listed as candidates. In
  a class built on a library's type they may as well mean that one's `load(int)`, so `rows.next()`
  is a candidate for a `next(int max)` beside `Iterator`'s. Pinned: `Overloads`,
  `resolve_overloads_test.cpp`.
- **C#: a call that leaves out the only argument that says a `T`** (`Get(1)` of
  `Get<T>(int n, T value = default)`) is not one of that method for C#, and is offered here: which
  parameter names which type is not kept. Beside a `Get(int n)` of the class it is one of two; where
  only the base has that one, it is taken for the class's, wrongly. A call without any argument is told
  (`TypeCounts`).
- **What one of several functions of a name gives is told where all of them give one type.** In
  `u.kit(1).read()` nothing says how many arguments `kit` was passed, but in TypeScript
  ([there](#typescript-several-signatures)): `read` is a guess where `kit()` and `kit(int)` give two
  types, though the count of the call would tell them apart. Those that a class inherits beside its
  own are asked too (Java, C#, Kotlin, Swift), but not one of a base that is not in the index, nor,
  in the file of the class, one of a base in another file: its own is taken there. So is a class's
  only method in Kotlin, `kit(Int)`, where a call `kit()` of the file goes on to a function outside
  the class, of another type: the types engine looks no further. What `fun held() = kit(1)` hands on
  is told to other files, and in its own where the reader sees the same functions `kit`:
  `u.held().read()` in another class of that file is a guess. Pinned: `OverloadsGive`,
  `OverloadsOfABase`, `resolve_overloads_give_test.cpp`, `WhoseFunction`,
  `resolve_hidden_functions_test.cpp`.
- **A class called like one of another file.** A bare `open()` in a class `Till` whose base is not
  here is at most a guess at the `open` of another file's `Till`; it was certain before 1.7. Ruby opens a
  class again, a `partial` class of C# and a Swift extension are parts of one, and those stay
  certain. Parts of C# have the same type parameters: `Till<T>` is no part of `Till`, and one that has
  a primary constructor as well, `partial class Till<T>(int n)`, is taken for none of the others.
  Pinned: `Namesakes`, `PartsOfAClass`, `resolve_namesake_classes_test.cpp`, `TypeCounts`.
- **C#: `Till` and `Till<T>` are told apart behind a `:` alone.** No fact says how many types a name is
  given. `class Till<T> : Till` is built on the other one, for no class is its own base; where a third
  is in view, `Till<K, V>`, that base is a guess, whichever is nearer. What is called on it is certain
  where one of them alone has it and none of the others may inherit it. Where the third is a library's,
  which nothing here shows, the plain one of this workspace is taken for it, wrongly. Elsewhere a `Till` is the nearest one, by its file or
  its project: in the body of `Till<T>`, and in a file or a project with a `Till<T>` alone, it is taken
  for that, wrongly. Where both are as near it is a guess at each. Pinned: `BuiltOnANamesake`, `NamesakeBases`, `resolve_namesake_classes_test.cpp`.
- **Swift outside of a package.** Where no `Package.swift` says which files are one module, as in a
  project of Xcode, a class named in another file is most likely the one of that name and no more: an
  `extends` edge is a guess. What such a base has beside a method of the class makes a call of both
  a guess too, but a method that only it has is not found by the bare name: `open(file:)` in a class
  that has an `open(url:)` leads to that as a guess, and in one that has none nowhere. Nor is it
  told what one of several overloads in another file gives, also where both say `-> Kot`: that the
  `Kot` of one file is the one of the other is a guess as well. Pinned: `SwiftLabels`,
  `OverloadsOfABase`.
- **Dart: the class that a mixin is `on`** is no base of it: `shut()` in `mixin Mix on Till` is a guess
  at the `shut` of `Till`, or nothing where many are called so.
- **Kotlin: a base that is not in the index hides what the others have.** Which of the names behind
  the `:` is the class and which an interface is not read, so `shut()` in `class Till : Gone(), Mix`
  is a guess at the `shut` of `Mix` also where `Gone` is an interface, and two of them would be an
  error. Pinned: `BaseOrder`, `resolve_base_order_test.cpp`.
- **Scala: a trait that is not in the index may have the member of a class here again**, and stands in
  front of it. With `trait Act extends Actor { override def stop() }` and `class Till extends Act with
  Stash`, `stop()` is a `Stash`'s where that overrides the `Actor`'s as well. What `super.stop()` finds
  is a guess for it; a bare `stop()` is taken for the one of `Act`. In Spark 4,660 of 216,311 certain
  uses are such ones, nearly all `test("..")` of a suite with a trait of scalatest that has no `test`,
  and none of them is wrong; `super` asks for 81. A method that does not say `override` is taken for
  one that no library has. Pinned: `BaseOrder`, `resolve_base_order_test.cpp`.
- **C and C++: a value called as a class, whose type nothing says, is a guess at that class.**
  `auto box = open(); box.shut()` leads to the `shut` of a class `box`, which it may be. Where its
  type is told it is of that alone: `node *node`, `struct config { .. } config;`. In C the
  declaration of a variable says it in whichever header it is, and so does a typedef that one file
  alone has, where an `#include` names that header and no directory is known to hold it. Pinned:
  `CppValueNames`, `resolve_cpp_value_names_test.cpp`, `CReceivers`.
- **C#, Swift, Kotlin: a local called like a type, whose own type nothing says, is taken for the
  type.** `var tools = d; tools.Pick(1);` beside a class `tools` with a static `Pick` is a certain
  call of that. Go, Java and Scala ask first (`Collector::hide_untyped_locals`); Kotlin's facts say
  enough for it, those of C# and Swift do not mark a receiver (`@reference.local`). By custom a type
  there begins with a capital and a local does not. Pinned:
  `PinnedAnUntypedLocalIsTakenForTheTypeOfItsName`, `known_limits_test.cpp`.
- **Scala: what is no reference.** A call with a type written for it (`pick[Int]`), and a type in a
  signature (`def run(conf: SparkConf)`); `new`, `extends`, an import and any other call are. An
  implicit conversion, a `given` and a type that an `import x._` of a value brings in are not
  followed.
- **Not followed to the base's constructor**: Scala's `class Sub extends Base(1)`, GDScript's
  `super(1)`, and `super(1)` in a class without a name (`return class extends Base { ... }`). A Dart constructor marked `const` is no definition.

## Kinds of a definition

What each construct is: [kinds.md](../plugins/kinds.md).

- **Python: a class over an enum or a protocol of the project is a `class`.** `class
  Color(BaseColor)` says nothing of `BaseColor` in its own file, and a file's facts never
  depend on another's: per-file caching rules it out. A direct base named `Enum` or
  `Protocol` (and the standard library's and Django's others) is read by its name.
- **Objective-C: an enum made by a project's own macro is none.** Apple's are read
  (`NS_ENUM`, `NS_OPTIONS`, `NS_CLOSED_ENUM`, `NS_ERROR_ENUM` and their `CF_` twins:
  `parse/enum_macros.cpp`), in a header read as C or C++ too; `typedef SHOP_ENUM(long, State)
  { ... };` is not, for nothing in the file says what it stands for. A declaration with no body
  (`typedef NS_ENUM(NSInteger, State);`) defines nothing.

## Writes

- **Swift: a mutating call on a property is a write only where the standard
  library's value type is proven.** `self.lines.append(l)` writes `lines` when
  Tier 3 proves the receiver an `Array` (`[T]`), `Set`, `Dictionary` (`[K: V]`
  too) or `String` and the plugin's `types.mutating` lists the method
  (`types/value_writes.cpp`). A workspace struct's `mutating func` is not told from
  another (no modifier says it), and a bare `lines.append(l)` has no reference
  to mark: the first is a read, the second no edge. An extension that gives one
  of those types a non-mutating method of a listed name (`func append(to:)`)
  would be taken as mutating. Pinned: `AWorkspaceMutatingMethodIsARead`,
  `AnUnprovenCallLeavesTheRead`, `resolve_swift_values_test.cpp`.
- **Swift: a subscript assignment writes the property unless its type is a
  class this file declares.** `self.lines[0] = l` writes `lines` (arrays and
  dictionaries are values: `queries/facts.scm`). Where Tier 3 proves the
  property of a class declared in the same file, the subscript's setter runs on
  the object and the property is read (`types/value_writes.cpp`,
  `ASubscriptOfAProvenClassIsARead`). A class of another file, or of a library
  (`NSMutableDictionary`), is no type extraction can tell from a struct, since
  each file is extracted alone: that subscript set stays a write. Pinned:
  `ASubscriptOfAnUnprovenTypeIsAWrite`.
- **Swift: a file type named as a standard value type proves neither.** Tier 3
  names `[Int]` `Array`, as it does a `class Array` of the same file: beside
  such a type no `Array` site is proven either, so `self.lines[0] = l` stays a
  write and `self.lines.append(l)` a read. Pinned:
  `AFileClassNamedLikeAValueTypeProvesNothing`.
- **No value-type element writes elsewhere.** PHP's are writes (arrays are
  values). Rust's `self.lines[0] = l` reads `lines`, and `x.items[0] = l` reads `items`
  in C and C++; in C#, Go, Java, Kotlin, JavaScript, Python and Ruby an element write
  goes through a reference and writes no field.

## In an editor

What a request about one place leaves out. Each answers less and nothing wrong, but where it says so.

- **Completion behind `x.` lists what `x`'s type declares in its own file**, in the
  package's files where the language has packages or namespaces (Go, Java, Kotlin,
  C#), and what its proven bases declare. Not listed: members a Ruby class gets
  where another file reopens it, a Rust `impl` or a Swift extension in another
  file than the type, and extension functions (`fun Store.size()`). Nothing is
  listed for a receiver whose type Tier 3 does not know and no declaration spells.
  No fact says that Python's `self.repo = ...` makes a field, in a class with no base.
  Behind a call of a method that gives what a type of another file gives, `make() { return
  this.repo.find(); }` with an imported `Repo`, it lists the members of the first type, `Repo`, and
  not of what `find` returns. That one is wrong, and definition and references of it are right.
- **In a buffer that is not saved, an import that was typed since is followed in TypeScript,
  JavaScript and Python**, and in Java, Kotlin, Scala, C#, PHP and Elixir, whose imports say whole
  names. In another language the hierarchies and completion have what it brings once it is saved, and
  document links go by the imports that the saved text has too, so a file that was never saved has
  none.
- **Who calls a function through a module that is changed and not saved is told for the open texts
  alone.** `bridge.ts` takes `open` from another file by now, in a buffer: the call hierarchy lists the
  callers in saved files behind it as they were indexed, until the save. `references`, `rename` and the
  type hierarchy ask those files again.
- **An alias of Kotlin's, `import quay.Berth as B`, that was typed and not saved** leads nowhere: no
  jump, no caller and no subtype by `B` until the save.
- **A default that is handed on by a variable**, `import Q from "./quay"; export default Q`, gives its
  importer no other name for `Quay` in a buffer that is not saved.
- **A document that is opened with a text that ulsp does not read as source** (over 4 MiB, minified, a
  NUL in it) beside an indexed file of another text: until the save `references` and the call hierarchy
  have the places of the indexed text, which are other places of this one, and a rename is refused.
- **In a file that was never saved an overload is told by how many arguments a call passes** (Java,
  Kotlin, C#, Scala), and not by their types. Of two that take as many the jump offers both, the
  hierarchy lists the call for neither, and a rename of either is refused until the save. One method in
  ten shares its name and number with another of its file in spark, spring-boot and aspnetcore.
- **C#'s `[Audit]` in a file that was never saved means the `AuditAttribute` of the workspace where it
  has one**: of two, which `using` brings which is not asked, and the rename is refused until the save.
  In a file that was edited it is renamed where it stands as it was indexed, below the same `using`s; one
  that was typed since stops the rename.
- **C#: a type that is given the short name of another attribute.** `AuditAttribute` called `Trace`, beside
  a `TraceAttribute`: `[Trace]` is an error to the compiler then, and nothing asks. The other way round,
  `TraceAttribute` beside a `Trace`, the attribute is written whole.
- **A label of a Python call that was typed since has no definition until the save**, `rope` in
  `tow(rope=1)`. In a call that stands as it was indexed it has, wherever in the file that is by now.
- **A call that only its name speaks for is in no call hierarchy until the save**: `other.moor()` on a
  value whose type no declaration spells. The jump at it offers what is called so.
- **A new type of a language with packages (Java, Kotlin, C#, Go) that two open files share before
  either is saved** is known in its own. A rename of it names the uses in the other and is refused until
  the save.
- **Go's `implementation` and `typeHierarchy` of a type follow what it names**: an
  embedded struct or interface. A type that satisfies an interface by its methods
  alone has no edge to it, so an interface nothing embeds answers nothing. Of a method
  they answer: it has an edge to the interface's.
- **A local is renamed only where every use is proven.** Go's `sizes{total: 1}` is
  a member or a map key by the type of `sizes`: where that type is not in the
  workspace, a local `total` in scope there is not renamed, and the refusal names
  the line. Java's `case red:` is an enum's member or a constant, and is not told apart
  either. A variable of the whole file that is no definition of its language's
  index (PHP's `$total` outside every function) is not either.
- **A parameter that calls name is renamed only where each such call is proven to be of its
  function.** Refused, with the lines: an override, an overload with a parameter of the name, a
  constructor a subclass inherits, `super(size: 1)`, C#'s `new(size: 1)`, `partial(total, size=1)`.

## What a rename leaves without a word

Each of these breaks the program, and nothing in the answer says so.

- **A lone carriage return ends no comment.** In a file whose lines end so (Mac OS 9), all that follows
  a comment in Python or Ruby is in it to the grammar: a definition there is found, its uses behind the
  comment are not, and a rename leaves them.
- **A file over 4 MiB is in no index**: `references` and `rename` leave out what it uses, open or not.
  The MCP `rename` names such a file (`passed_over`), an editor's does not.
- **A file of another workspace folder that uses a name with no import that says so** (Ruby's autoload,
  C#'s namespaces) does not stop a rename, which is of one folder.
- **C and C++: a macro of a header outside the workspace** whose text names a local of the function
  that uses it. A macro of the workspace stops the rename (`lsp/rename_macros.cpp`).
- **C#: a table of labels.** Arguments given by reflection (`Activator.CreateInstance`) name no
  parameter. In Python, Ruby and PHP a call that hands on a table (`total(**opts)`) stops the rename. Not
  where the file calls the function by a variable of another one, `f = total` there and `f(**opts)` here: that
  file names neither the function nor the parameter.
- **Ruby: a label in quotes**, `area('w': 1)`, where the parameter `w:` is renamed. Of `area(w: 1)`,
  `area(:w => 1)` and `area(w:)` each is written or asked about.
- **Python: a class that a call makes**, `type("Small", (Shape,), {"area": area})`. Its `area` is the
  text of a key.
- **C#: `var pair = (till.Level, 1)`** calls the first of the two `Level`. A rename writes
  `(till.Drawer, 1)`, and `pair.Level` finds none. `new { till.Level }` keeps its member, as
  `new { Level = till.Drawer }`.
- **GDScript: a function that a script gives anew** below `extends Till`, by the name of a class. Below
  `extends "res://till.gd"` the rename is refused.
- **What a doc comment says of the name**: `@param {import('./a').Till}`, `{@link Till#open()}`, `>>> area(3)`
  in a docstring. A rename writes none of them and lists none. Where a tool reads them, `checkJs` of
  TypeScript or doctest, it fails from then on.
- **A method that an object is given from outside, when that one is renamed.** `t.open = () => 5` of a script
  or Lua, `def s.area` of Ruby: the method of the class that it runs in place of stays, and `t.open()` with
  it. The other way round, from the method of the class, a rename asks (`GivenFromOutside`).
- **JavaScript: a second function for an object whose class is a function.** `Till.prototype.open =
  function () {}` is no method to the index, and `t.open = () => 5` in another file is not told when that
  one is renamed. Of a `class Till` it is asked about, as Ruby's and Lua's are.
- **TypeScript: a member that `declare global` gives a library's type**, on a value of another type of a
  library that is built on it.
- **The new name taken in another file**: by a top-level method of Ruby, a function of a header of C, a
  `from tills import *`. A compiler tells of the second. What uses the new name of a library in another
  file is told where that file sees the definition for certain (docs/engine/mcp.md): not of Swift, whose
  files are one module for the directory of a target, nor of a script of JavaScript that is no module, a
  namespace of C# below the one that is asked about, or a function of C that a program links in place of the
  library's. In Dart, GDScript, Luau, Bash and the others without a query of their scopes
  (`queries/locals.scm`) a variable of the new name is not seen either. And `textDocument/rename` says
  nothing of any name that is taken, but for a variable's.
- **The new name in a block of Kotlin that runs on another object** (`with(till) { load() }`), where that has
  a member of it: the member would win, and the type of what the block runs on is not looked at.
- **TypeScript: a class that is given where another class is wanted** (`go(r: Runs)` with `go(new Job())`,
  each with a `run()` of its own and no private member), and **a hook that is a field** of a type all of
  whose members may be missing, `run?: () => void`. A rename of `Job.run` asks about neither; `relations`
  says of both that something may be called through them.
- **PHP: `new namespace\Sub\TILL`**, in another case than the class: `TILL` behind the word `namespace` is no
  reference. In the case of the class it is asked about.
- **What a name says to code that reads it at run time**: a field of Go that begins with a small letter from
  then on is left out of its JSON, `from till import *` of Python takes no `_open`, and Rust's
  `#[derive(Serialize)]` writes the new name. No answer says so.
- **Rust: one of two files that are built under two conditions** (`#[cfg(unix)] mod unix;`, and `use
  unix as sys;`): the function of the name in the other one is another function, for all that is read
  here. Of two modules that are written out in one file, under a `#[cfg]` each, a rename asks.
- **TypeScript, JavaScript: a declaration file that is not beside the code** (`types/till.d.ts` of
  `lib/till.js`). Where it is, each of the two asks for the other.
- **A module that is found by its file**, of Haskell, Elm, OCaml or Perl, when it gets another name: the
  file stays, and no answer says so. Of a public class of Java the MCP `rename` moves the file, and
  `textDocument/rename` does not.
- **Rails: the table of a model**, and what else is named after it by convention: the directory of a
  module, a fixture, a partial. The file of the model the MCP `rename` names, in the roots that Rails
  sets by itself; `textDocument/rename` says nothing of it. An association (`belongs_to :customer`)
  stops both.

## Types of a value

A value nothing types has no type, whatever its name is given later (`types/doubts.hpp`). In Python,
JavaScript, Lua and Ruby a member that nothing declares has a type for certain only while no other
file, and no class that may share an object with its own, writes one of that name
(`resolve/member_writes.hpp`); in Python what is written on an object that nobody knows the class of
does not count against what a method gives its own. A list's element has one only while the list is
just read by index. Then:

- **More is uncertain than has to be.** A `None` or a test's fake written into `box.api`, where `box`
  is known to be a Box, and in the other three languages where it is not, makes every
  `box.api.run()` a guess. Declare the field (`api: Store`) and it is certain again. In Lua a `local api = make()` of another
  file counts as a write of the global `api`.
- **Python: an object is taken for no module unless something says so.** A module's variable
  (`apps = Apps()`) is written from outside by a name that an import binds (`registry.apps = x`), by
  `import_module()` or by `sys.modules`, and the module goes by its own name. `config.apps = x` on a
  parameter, an element or an attribute leaves the variable proven. Of 55,900 such writes in eight
  projects (28,500 files, Home Assistant, Django, Spark and Wagtail among them) 24 were to a module,
  which the code had out of a table (`module = cache["a.b"]`) or a loop over `sys.modules`. 23 gave it
  a function, one an object for a variable of a library. Not seen either: a module that another one
  hands on under a second name, and `sys.modules` or `import_module` by another name
  (`from sys import modules`, `import sys as system`): none of 28,500 files writes through one.
- **Python: `query or Query()` is a guess where nobody says the class of the parameter `query`.** No
  call in the workspace may give it another, and that proves nothing: a class below calls the
  `__init__` by `super()`, others by `cls(**kwargs)` or under a second name, and none of those is
  seen. Write `query: Query | None = None` and it is certain. Untyped as well: what an unannotated
  function yields, to a `for` or by `@contextmanager` to a `with`.
- **Python: who writes an attribute behind the back of its class is not seen.** After `self.client =
  Client()` in a method, `self.client` is a Client for certain, though another file has
  `response.client = self` with a `response` of no known type. Type checkers take it so as well: the
  class says what its objects hold ([README](README.md), "What an object is given"). It is wrong where
  such an object is one of the class and is given something else, a test's fake most likely. Django,
  Spark and Home Assistant have 1,190 such writes to an attribute that some class gives itself. Of 97
  that were read none was wrong: 91 are to an object of another class or to a mock, four give the
  object what it has, and two, a mock for what a function of the file makes, say whose object it is
  and count. In the file of the class they all count, as they do for what its body has (`till =
  Till()`), where a framework may put another thing into each object, and for a name that more than 64
  classes write (`few_have`). A write by the class of an object (`type(box).api = x`) in the file of
  the class is not seen. A parameter whose annotation is a type variable or an alias (`T`, `type Some =
  Box | Till`), of this module or of an imported one, is an object of no known type.
- **Python: an annotation above a class of the same body is either that one or the module's.** `def
  row(self) -> Row` above a `class Row` of its class means that one from Python 3.14 on, and the module's
  `Row` before that: a guess, and so is what is called on it. By `from __future__ import annotations` or in
  quotes the name is that of the class below, for certain; what is called on it stays a guess. So it is
  the one below where nothing else has the name, which is an error before 3.14. An attribute of the class
  is what an annotation means only below it. In Django, Home Assistant and
  Spark no annotation stands above a class of its body that the module has as well (2026-12-31).
  Pinned: `PythonAnnotations`.
- **Python: `self` is the object of the class around it, whatever a method assigns to it.** After
  `self = other` a `self.run()` still is the class's own `run`. Of 99,421 methods in Django, Home
  Assistant and Spark six do so, and each gives it another object of its class (`self =
  self.coalesce(1)`). Three have a `lambda self:` in them, whose `self` is taken for the method's. A
  `cls` that is given anew is a guess (`extract/called_on.hpp`). A static method is known by
  `@staticmethod` and `@abc.abstractstaticmethod` alone: below `from builtins import staticmethod as
  detached` its `cls` counts as the class.
- **Python: a class held in an attribute is one class only while nobody below holds another.**
  `client_class = Client` and `self.client_class()` make a Client, also for a class below in another
  file, whatever a class beside that one holds. In the class that has the attribute it is a guess once
  one below has its own, or once there are more than 512 of them (`Relations::reached`): `self.client`
  of Django is a guess in `SimpleTestCase` itself, and certain in a test class with few below it. What
  an object gives that is called (`till()` with a `Till.__call__`) has no type.
- **Python: `Child().me().run()` is `Child.run`, where `Base.me` returns `self`**; but where it
  returns `[self]`, a list of whichever, `run` of the element is a guess in another file.
- **TypeScript, JavaScript: `this` in an object or a function that a member gives** (`{ it: this }`,
  `() => this`) is the object it is read of in the same file, and a guess in another. A
  `static make() { return new this(); }` gives no type.
- **TypeScript, JavaScript: what an imported value gives** is followed where the file that writes it
  says what it is (`export const repo = new Repo()`, `repo: Repo`), and is a guess where that is told
  by more than a name: a property of an object that is written out (`api.repo.find()` of
  `export const api = { repo: new Repo() }`, whose functions alone have a name here), what a library
  makes (`z.object({ .. })`), a `let own = repo`, which may be given another, and JavaScript's
  `export let repo`. Pinned: `ImportedChains`.
- **TypeScript, JavaScript: a base named by a path of two names.** What `class A extends z.iso.Day`
  inherits is a guess, whether `iso` is a module that z's hands on or a `namespace` in it. The class
  itself is certain, and so are the members of an `extends z.Day`.
- **TypeScript, JavaScript: a function expression called as what holds it.** A rename of `open` in
  `const open = function open() { open(); }` writes the call in it, and not the name behind
  `function`, which that call means; nothing is asked. Rename that name by hand.
- <a id="typescript-several-signatures"></a>**TypeScript: what a function with several signatures
  gives, where what is written does not say which is meant.** `find('a').run()` goes by the first
  signature that takes a text, one that takes `'a'` alone before it, and by the number of arguments. An
  argument is told by how it is written, or as a `string`, a `number`, a `boolean`, a list or a
  function by its type. A guess stays: one of a named type (`find(row)` beside `find(at: Desk)`), or
  one that may be null, where another signature is left that gives something else; `find(on)` of `on?:
  false` and `on?: boolean`; one of an interface that has another member between two signatures of one
  name; `find(1)` of `at: 1` and `at: number`, for a number is told as one and not as which; a call with its own type arguments (`find<Row>()`) or a `...list`; a type with several call
  signatures and no name for them (`interface Find { (at: string): Row; (at: number): Desk }`); and the
  signatures of two interfaces of one name, of which no order is known. In a JavaScript file no call
  tells what it passes. The call itself is a candidate of each signature. In a buffer that is not
  saved, an edit of a word that a call passes (`const one = find('row')`) is one of what `one` is:
  until the save the editor reads the names of the file from its text, as after an edit of an import.
  Pinned: `SeveralSignatures`, `SeveralSignaturesInJavaScript`, `KeptTypes`.
- **TypeScript, JavaScript: a value beside another kind of value in a list.** After `[far(), row]`
  nothing knows `row.run()` where `row` is `const row = new Row()`, nor `this.row.run()` in any
  method of the class: a guess, by the name. A parameter or a variable whose type is written keeps
  it. Python loses that one too.
- **TypeScript, JavaScript: a condition with an empty list, and a variable that is null later.** The
  element of `x ? [] : this.rows` is of no known type, nor is `row` after `let row = new Row();` and
  `row = null`. What a function returns in two places is told (`if (x) return []; return this.rows;`).
- **Python: some of what binds a name of a module again is not seen**, and the name stays certain:
  an assignment in a function that says `global run` (an import there is seen), `case run:`,
  `globals()[name] = ..`, `setattr` on a module, and what a module's `__getattr__` gives. `run =
  None` under an `if` or a `try` is left out on purpose: nobody calls it. A `lambda` at the top
  counts as code that runs where it stands, and so its name is what was bound above it. A name that
  a star brings and a builtin has (`open`) takes the builtin's place. Nor is it seen that another
  module changes an `__all__` (`kit.__all__.append("run")`).
- **Python: a type that a module binds twice, with an annotation of it between, is either class.**
  After `def go(till: Till)` between an import of `Till` and a `class Till`, or in a method of that
  class, `till.open()` is of both, as Python before 3.14 reads the annotation as the import's. So is
  `Till().open()` in any function of that file, which reads no annotation: nothing tells which of
  them a type was read from. A star counts as an import of what its module has, and one of a library
  of everything.
  `from __future__ import annotations` settles it; the version that `pyproject.toml` asks for is not
  read. Pinned: `PythonAnnotations`.
- **Python: a type in quotes is read in an annotation alone.** `cast("Till", x)`, a `TypeVar` with
  `bound="Till"` and `Kind: TypeAlias = "Till | None"` name nothing for it, nor does an annotation
  whose text has an escape or a prefix, or is written in two strings. What stands in `Literal[..]` is a
  value, also where an import gives that another name (`Literal as L`); by `L = typing.Literal` it is
  read as a type. Pinned: `QuotedTypes`, `PythonQuoted`, `EngineMcpQuotedRename`.
- **Python: an import of a module that is not there is a library's where nothing here is called as its
  first name is.** `from app.till import alpha`, with an `app` that the file finds, is a use that is
  told with `alpha`, for `till.py` was moved. `from till import alpha` is not, once no file and no
  folder that it could be is there: a library of that name reads the same. Pinned: `LostModule`.
- **Python: a module beside a file is a guess where the file may be run as a script or not.** In a
  package `import aiohttp` beside an `aiohttp.py` is the library's where the file speaks of its
  package anywhere (`from . import a`, `import shop.a` in `shop/`), and either in one that does not:
  `script/countries.py` of Home Assistant, `from hassfest.serializer import ..`, is started by its path
  and means the folder beside it. Of 296 such statements in Home Assistant, Django and Spark 9 are
  guesses for it, each to the right one. A file that puts a folder on `sys.path` itself is not read
  for that: three tests of Django do, and `from app1.models import ..` has no edge there. In a folder
  without an `__init__.py` the file beside it is certain, but for a name of Python's library, a file
  with a relative import, and a module that the root has too. Pinned: `PythonRoots`.
- **Python: a module that the root of the workspace and a project inside it have is a guess in the
  project.** With an `app/models.py` at the root and in `backend/`, `from app.models import Row` in
  `backend/app/main.py` or `backend/tests/test_row.py` is of either: the folder that the program is
  started in says which, and nothing here tells it. So is `from shop import Row` in `tests/shop/`
  where that folder has an `__init__.py` and `tests` has none. Of 91,900 imports that the root of
  Django or of Home Assistant answers none has the choice. Pinned: `PythonRoots`.
- **Ruby: `require "kit"` of a file beside the importer is a guess**, but in a folder called `lib`,
  `test` or `spec`: it is found there only where somebody has put the folder on the load path, which
  is not read, and `require "json"` in `lib/shop/` is not `lib/shop/json.rb`. `require_relative` is
  certain. Pinned: `RubyRequires`.
- **Python: a value that a class's body gives under a condition has no row.** Nothing is said of the
  uses of `Row` below `if NEW: Row = int` in `Box`. Of a class or a method there it is a guess whether
  that one is meant or the module's, where that has one of the name (`PythonUses::or_outside`), also
  where both stand under the same condition. Pinned: `PythonClassScopes`.
- **Python: a name that two statements may give is a guess**, also where the one that is meant is
  plain to a reader: `try: from lib import run`, `except ImportError: def run()` where the library
  is never there, `if NEW: class Field` with an `else: from lib import Field`, and a value under a
  condition (`if fast: run = quick.run`). What stands in the same arm as the class means that one
  (`extract::PythonArms`); what stands outside, or in a second `if NEW:` further down, either. An
  arm in a loop, or of an `except*`, is not told apart. In ten projects (29,900 files) that was 333
  of 1,074,000 uses that were proven before the rule was: 173 in Home Assistant, 82 in FastAPI, 71
  in Django, 23 of FastAPI's in the arm itself. Pinned: `PythonNames`, `PythonArms`; held to Python
  by `bin/qa python-names`.
- **Python: what stands in for a library's object is a guess.** After `except ImportError: db =
  _Db()`, `db.open()` lists the `open` of the classes of the file; after `db = other()` it lists
  nothing, as whichever `open` the workspace has says nothing of it. Where the name is a value of
  another file and a function or a file here too, the value's `open` is not listed. `db: object` is
  believed, whatever `db` is given: `db.open()` calls nothing. `bin/qa python-names` counts the last
  two, and passes. Pinned: `PythonValues`.
- **Python: a name that more than 128 statements of its module bind is told by none of them**: a use
  of it is a guess or none, as one of a name with that many definitions, or each call of a generated
  module would go through them all. Pinned: `PythonSteps`.
- **Python: two values of one variable take the type of what it was read from.** After `row =
  self.row` and `row = Other()` nothing knows whose `self.row.run()` is, and after `two = one` and
  `two = Other()` nobody knows `one.run()`: a guess, by the name. The result of a call and what a
  function is handed are copies, and keep theirs.
- **Python: a method that gives `self` or another object of its class** (`return self if ok else
  Row()`) gives an object of the class. Asked of one of a class below it is either: a guess in the
  same file, the class's own in another.
- **Python: a class makes instances of itself where a base of it is not in the workspace**, whatever
  the `__new__` of that base gives.
- **A write that names no member** is not seen, and the edge stays certain: `setattr(box, name, x)`,
  `box.__dict__`, `mock.patch.object`, `Object.assign(box, all)`, `instance_variable_set`.
- **A class whose base is a value** (`class Low(make_base())`, a base imported and then given another
  name by an assignment) is not known to share an object with the class it extends.
- **An inline script of a PHP or ERB page** that writes a member is not read for this.
- **PHP: an argument taken by reference** (`function fill(&$x)`) keeps the type it had before the call.

## Rust

What needs macro expansion, or what cargo would evaluate, stays unknown or a candidate:

- **A path in the code through `mod r#type;` is a guess.** `r#type::text()` and `crate::r#type::text()`
  are read as `type::text()`, so which module of the name is meant is not told, and the edge is a
  candidate. What a `use` names there is certain, and so is the file, `type.rs`. Pinned: `RustEscaped`. A
  rename of the module is refused, for its file would have to go along. Pinned:
  `AModuleWithAnEscapedNameIsNotRenamedWithoutItsFile`.

- **A `fn main()` at the top of a module is taken for a program's.** Which file is the root of a crate
  no file says, and a rename of the one that starts a program breaks it. So a rename of
  `cli::main` is refused, though the program calls it by that name: rename it by hand. Of three large
  projects (rust-analyzer, tokio, bun) three functions are such; `main(args)`, which starts nothing, is
  none. Pinned: `EntryPoints`.
- **What a macro makes.** An item a macro writes (a `derive`'s `impl`, `bitflags!`' type) is no
  definition, so a use of it has no answer. In a macro the engine does not know, every use is a
  candidate: `select! { x = size() => x }` may call `size`. The macros it knows to take expressions
  are listed in `extract/rust_macro_names.cpp`. In those a variable has its type, so
  `assert_eq!(row.near().grade(), 1)` is certain, but not where the tokens bind a name of their
  own, declare anything (`let`, `fn`), or a chain goes on behind a turbofish or a `(..)`. A macro
  of the workspace is not among them, though its rules may say `$row:expr`. Pinned:
  `MacroTokens`.
- **An item a macro is given** (`cfg_net! { pub fn connect() {} }`) is a definition where all of the
  call's text parses as items, which it does not in `cfg_if! { if #[cfg(unix)] { .. } }`, `mock!` or
  `bitflags!`, nor in a call in a function's body, nor in the fifth of five calls one in another. It
  and what it uses are candidates where the macro is another crate's (but for `thread_local!`,
  `lazy_static!` and pin-project-lite's `pin_project!`), hands the items to another macro, or has a
  rule that does anything but write them back in place. A macro that drops them, or makes others of
  them, still leaves the definitions as written: `ulsp` expands nothing.
- **A name inside a format string** is an unexplained use, no edge: `println!("{LIMIT}")` reads
  `LIMIT`, the string is one token here, and what a macro of its own does with one is not known.
  `rename` and `edit_symbol` stop at it.
- **What cargo decides.** A crate a `[patch]` may replace, a dependency that differs by target:
  candidates. A root a build script writes to `OUT_DIR` is not here.
- **One of two items under `#[cfg]`** is a candidate, from code under the same condition too: which
  condition holds is not worked out, nor that two exclude each other. So is the only one of its name
  beside the glob of a crate or a macro that may write items
  ([the rule](README.md#rust-cfg)). Two inline modules of one name, `mod net { .. }` under two
  `#[cfg]`s, are read as one: a path from another crate finds what only the private one has.
- **A module named in a path** (`limits` of `limits::MAX`) is followed, never listed as a use of
  the module.
- **A type parameter's associated type** (`S::Error` with `S: Sink`) has no answer: only a path
  that starts at a type or a trait does.
- **A path through a type alias** (`type K = Kind; K::new()`, `K::One`) goes on in what the alias
  names. An associated type (`type Output = Item;` in an `impl`), one made by a macro and an
  alias of what is no path (`type P = &'static Kind`) end where they stand.
- **`#[path]` in an inline module** (`mod a { #[path = "x.rs"] mod b; }`) leads to the file, but the
  file itself does not know whose module it is: its `super` is a guess, and a candidate.
- **A type's own method and a trait's of the same name** are two candidates where they take `self`
  differently (`&self` and `self`: which rustc tries first depends on the value), where the type's
  own is for some of its values (`impl Store<u8>`), under an `#[cfg]` or private to another module.
  Else the type's own is the answer, as for rustc. A trait implemented for `&Store` is not read.
- **A `use` in a function that starts at one of several of its block** (`#[cfg(unix)] use sys::a;
  #[cfg(windows)] use win::a; use a::f;`) is read by the resolver from the module: what `a::f` is
  there is a candidate, and nothing where the module has no `a`. So are both where no manifest says
  which edition it is. An `a` that a glob of the block shows is found, but not where that glob starts
  at what the block binds or shows itself (`use crate::*; use c::*; use a::f;`), nor where 16 other
  globs stand nearer. Pinned: `RustStarts`, `resolve_rust_starts_test.cpp`. A rename, which
  reads the blocks (`RustLinks`), knows the statement itself.

## Speed

- **The first highlight of a document version reads the whole file**
  (`engine/src/lsp/highlight.cpp`): the locals and injection queries, and one parse of each
  embedded text the range touches (a `<script>`, a fenced block, all the Ruby of an ERB file). A
  name in the range may be declared anywhere in a scope around it, a combined injection gathers
  its ranges from the whole file, and an embedded text is parsed from its start, so none can be
  cut to the range without giving a different answer. They are kept with the version: the next
  range costs what it shows (`EngineSteps.ASecondRangeCostsNothingOfTheEmbeddedTextAroundIt`).
  A change makes a new version, which reads again; an embedded text is not parsed incrementally.
- **An index killed while it resolves names starts resolving again.** What it had extracted is
  kept ([cache.md](../engine/cache.md#before-the-first-checkpoint)); resolving and the first
  checkpoint are a tenth of a cold index, on one thread, and have to fit into one run.
- **A command of its own parses each file that writes the name in a comment.** The facts of a file
  are about its code; that a word stands in a comment only a parse tells. The daemon parses such a
  file once and keeps what it learned, `ulsp relations` starts anew each time: for `Searcher` of
  ripgrep some 45 ms, 32 of them the parses of seven files; before it looked beside proven callers it
  took a quarter of that. To know it without a parse the facts would need where a file's comments are, which is
  another cache format.
- **Rust: `use {a::{B}};` binds no name in the facts** (`plugins/rust/queries/facts.scm` has the
  braces after a path, not those before one). Where a certain edge from the file reaches `B`, the
  import is told by that; else it is an unexplained use, and other places of `B` in that file which
  no edge explains may be taken for another's.
- **A file is opened by every scan for a name in the first two seconds after its save**, and
  until the daemon has read it once more after them
  ([filesystem-changes.md](../engine/filesystem-changes.md#when-a-stat-shows-that-a-file-did-not-change)).
  The answer is right, it only takes longer.

## Files that are not in the index

An answer is about the files indexed. What ulsp leaves out by itself is reported
([config.md](../engine/config.md#what-is-left-out)); these cases are open:

- **A new directory named like build output is out until `git add`.** An agent that creates
  `src/deps/` and asks about it at once gets an answer without it, and the `status` that
  names it. Nothing tells such a directory from the output of a build that nobody ignored.
  Pinned: `GitAddAloneBringsADirectoryIn`, `left_out_test.cpp`.
- **A repository inside the workspace is judged by names.** Its own `.git/index`, and a
  submodule's, is not read: a committed `deps/` in there is left out and reported with no
  tracked file.
- **Reported as `unparsed`**: minified files ([config.md](../engine/config.md#gitindex)) and JSON over
  64 KiB. They are file nodes; what they call is not known. `ulsp status` names the first of them, and
  an answer about one says so; a "0 callers" of what only a bundle calls does not. A file over 4 MiB is
  not indexed at all, and `ulsp status` names it.
- **A name with a control character in it is indexed for no file and no directory** (a line end, an
  ESC): `ulsp init` and `ulsp status` say so, and no answer repeats it, as it does for a path that
  cannot be read. What is below such a directory may use a name that has "none found". None of 22 large
  projects has one. Test: `EngineWalkerLinks.ANameWithControlCharactersIsReportedNotIndexed`.

## Recall

Measured against SCIP on pinned revisions (`bin/qa scip`, gated on
`tests/corpus/scip/baseline.json`), not by a unit test. What is missing is
whole classes of symbols ulsp does not list or resolve, not single bugs.
C was measured 2026-12-23, on a dev build; "before" is
the build before the C and C++ rules of 2026-12-22 (`bin/qa scip <repo> --explain`):

- **C++ (`fmt`, 2026-12-24)**: definitions 88.1% found (0.7.0: 65.6%).
  **References** 75.5% found and 77.5% of the answers right (0.7.0: 20.8% and 40.1%). More than
  half of the 2 000 asked are at the use of a macro, such as gtest's `EXPECT_EQ`: SCIP files
  there what the expansion names, beside the macro. ulsp runs no preprocessor and answers the
  macro, and an answer for any symbol SCIP has at the place counts as right. What is missing
  most: 393 answers, at 15 places, only point back at the place. At a `TEST(...)` (374, at 10
  places) ulsp lists a definition of its own and answers with that, not with the macro. At the
  name itself 649 of 732 are found (88.7%) and 88.9% of the answers are right (0.7.0: 55.7% and
  67.2%).
  **Certain edges**: 90.1% are right raw and 93.1% adjusted, under the plan's 95%. It was 93.4%
  and 96.3% on 4 985 edges in 0.7.0; there are 15 647 now. `adjusted` counts 1 057 wrong. On
  1 018 of them SCIP says nothing: 593 are in the text of a macro, 582 of those in the googletest
  that fmt vendors (SCIP records mostly nothing for a macro that is never used), and 425 are
  elsewhere, most in templates and in the arguments of `EXPECT_THROW_MSG` and its like. They are
  not judged by the number C++ is held to, which is not to say right: of 216 drawn and read 213
  are right, one is wrong (`MOCK_METHOD` above) and two cannot be told
  ([scip-samples.md](../engine/scip-samples.md)). For the other 39 SCIP has another symbol of
  the name; 37 are right all the same, and two are wrong, both of the call of `xsputn` above. So
  of the edges SCIP has an opinion on, it confirms 99.7% (14 303 of 14 342), and on 8.3% of all
  it has none. Outside macros 93.6% are right raw (13 910 of 14 867).
- **C (Lua 5.4, not gated)**: definitions 93.8% found, references 98.6%; at the name itself
  1 409 of 1 420 (99.2%). Which edges SCIP confirms depends on the build it indexed. With
  the default one, where `lua_assert` is empty, 87.0% of the certain edges are right raw,
  92.2% adjusted and 91.0% outside macros; with the one of Lua's own tests, 94.9%, 95.3%
  and 99.4%.
- **What these numbers do not see**: a certain edge to a place where SCIP defines nothing,
  such as a declaration in a header, is not judged (1 224 in `fmt`, 2 185 in Lua).
- **TypeScript (`hono`, 2026-12-27)**: references 93.9% found and 94.0% of the answers right (1.3:
  75.4% and 85.8%). Of all 21 656 it is 94.5%, in zod 94.9% and in excalidraw 92.8%. What is missing
  needs the type of an expression that Tier 3 does not infer, or a definition that is not listed:
  - a member of a callback's parameter, `c` of `app.get("/", (c) => c.json())`: 804 of hono's
    1 188. It has a type since (`Callbacks`), and these numbers are from before;
  - an entry of an object literal, at its key and where it is read (`KEYS.ENTER` of
    `export const KEYS = { ENTER: "Enter" } as const`): some 3 800 of excalidraw's 8 642;
  - `Row["name"]`, 836 there, and a name in a pattern over what a call returns, 807: both have a type
    since, as has what is written in place (`InPlace`), but not `Row["name"]` through an alias of
    another file (`export type Name = Row["name"]`) nor a member of `A & { b: B }` in an annotation.

  `import "./till.scss"` goes to that file, where the compiler goes to `declare module "*.scss"`.
  **Definitions** 50.9% found. Of the 2 369 not listed, 1 568 are members of object and type literals
  (`{ Stringify: 1 }`, `type Opts = { buffer?: … }`), 290 parameters and 223 type parameters (taken
  out of the symbol table on purpose, #230), 282 a file's module symbol. Listing literal members is a
  plugin and resolver change (they would become member targets), not a fix to a single rule.
