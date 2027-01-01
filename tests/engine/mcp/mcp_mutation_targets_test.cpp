#include "index/mutation_safety.hpp"
#include "mutation_safety.hpp"

namespace ulsp::test {
namespace {

/// What a rename says that would shut a name of Go in its package.
constexpr std::string_view kUnseen = "is seen in its own package alone";

TEST_F(MutationSafety, GoPackageCollision) {
    check({{"a.go", "package store\nfunc fetch() {}\n"}, {"b.go", "package store\nvar load = 1\n"}},
          "fetch", "a.go:2", "b.go:2", "load", {}, false, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, GoOtherPackage) {
    const Files input{{"store/a.go", "package store\nfunc fetch() {}\n"},
                      {"other/a.go", "package other\nvar load = 1\n"}};
    auto after = input;
    after.at("store/a.go") = "package store\nfunc load() {}\n";
    check(input, "fetch", "store/a.go:2", {}, "load", after, false);
}

TEST_F(MutationSafety, GoInitDestinationWithoutCollision) {
    check({{"a.go", "package store\nfunc setup() {}\n"}}, "setup", "a.go:2",
          "what starts a program", "init", {}, false, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, GoExportLoss) {
    check({{"go.mod", "module example.org/shop\n\ngo 1.23\n"},
           {"store/a.go", "package store\nfunc Load() {}\n"},
           {"client/a.go", "package client\nimport \"example.org/shop/store\"\n"
                           "func run() { store.Load() }\n"}},
          "Load", "store/a.go:2", kUnseen, "load", {}, true, "client/a.go:", {}, false, false,
          false);
}

TEST_F(MutationSafety, GoUnicodeExportLoss) {
    check({{"go.mod", "module example.org/shop\n\ngo 1.23\n"},
           {"store/a.go", "package store\nfunc Éclair() {}\n"},
           {"client/a.go", "package client\nimport \"example.org/shop/store\"\n"
                           "func run() { store.Éclair() }\n"}},
          "Éclair", "store/a.go:2", kUnseen, "éclair", {}, false, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, GoUnicodeExportPreserved) {
    const Files input{{"go.mod", "module example.org/shop\n\ngo 1.23\n"},
                      {"store/a.go", "package store\nfunc Load() {}\n"},
                      {"client/a.go", "package client\nimport \"example.org/shop/store\"\n"
                                      "func run() { store.Load() }\n"}};
    auto after = input;
    after.at("store/a.go") = "package store\nfunc Éclair() {}\n";
    after.at("client/a.go") = "package client\nimport \"example.org/shop/store\"\n"
                              "func run() { store.Éclair() }\n";
    check(input, "Load", "store/a.go:2", {}, "Éclair", after, false);
}

TEST_F(MutationSafety, GoAstralExportLoss) {
    check({{"go.mod", "module example.org/shop\n\ngo 1.23\n"},
           {"store/a.go", "package store\nfunc 𐐀pen() {}\n"},
           {"client/a.go", "package client\nimport \"example.org/shop/store\"\n"
                           "func run() { store.𐐀pen() }\n"}},
          "𐐀pen", "store/a.go:2", kUnseen, "open", {}, false, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, GoTitlecaseIsNotExported) {
    check({{"go.mod", "module example.org/shop\n\ngo 1.23\n"},
           {"store/a.go", "package store\nfunc Load() {}\n"},
           {"client/a.go", "package client\nimport \"example.org/shop/store\"\n"
                           "func run() { store.Load() }\n"}},
          "Load", "store/a.go:2", kUnseen, "ǅata", {}, false, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, QualifiedAttribute) {
    check({{"App.cs", "namespace Shop { class AuditAttribute : System.Attribute {} }\n"
                      "[Shop.Audit] class Till {}\n"}},
          "AuditAttribute", "App.cs:1", "App.cs:2", "LogAttribute");
}

TEST_F(MutationSafety, GenericAttribute) {
    check({{"App.cs", "class AuditAttribute<T> : System.Attribute {}\n"
                      "[Audit<int>] class Till {}\n"}},
          "AuditAttribute", "App.cs:1", "App.cs:2", "LogAttribute");
}

TEST_F(MutationSafety, PlainAttributeIsWrittenToo) {
    const std::string audit = "class AuditAttribute : System.Attribute {}\n";
    check({{"App.cs", audit + "[Audit] class Till {}\n"}}, "AuditAttribute", "App.cs:1", {},
          "LogAttribute",
          {{"App.cs", "class LogAttribute : System.Attribute {}\n[Log] class Till {}\n"}}, false);
}

TEST_F(MutationSafety, GdscriptOverride) {
    check({{"base.gd", "class_name Base\nextends Node\nfunc scan():\n\treturn 1\n"},
           {"child.gd", "extends \"res://base.gd\"\nfunc scan():\n\treturn 2\n"}},
          "scan", "base.gd:3", "child.gd:");
}

TEST_F(MutationSafety, ObjcMessage) {
    check({{"Till.m", "@interface Till\n+ (int)open;\n@end\n"
                      "@implementation Till\n+ (int)open { return 1; }\n@end\n"
                      "int use(void) { return [Till open]; }\n"}},
          "open", "Till.m:5", "Till.m:7", "renamed", {}, true, std::nullopt, {}, false, false);
}

TEST_F(MutationSafety, GlobalAugmentation) {
    check(
        {{"base.ts", "interface Window { launch: () => void; }\n"},
         {"extra.ts", "export {};\ndeclare global { interface Window { launch: () => void; } }\n"}},
        "Window", "base.ts:1", "extra.ts:", "OtherWindow");
}

TEST_F(MutationSafety, GlobalAugmentationMember) {
    const auto extra = "export {};\ndeclare global { interface Window { launch(): void; } }\n";
    const Files input{{"base.ts", "interface Window { launch(): void; }\n"}, {"extra.ts", extra}};
    check(input, "launch", "base.ts:1", "extra.ts:2");
}

// Which block it is in says the tree: a comment closes none.
TEST_F(MutationSafety, GlobalInterfaceBehindAComment) {
    check(
        {{"base.ts",
          "export const n = 1;\ndeclare global { /* } */\n  interface Till { open(): void }\n}\n"},
         {"extra.ts", "export {};\ndeclare global { interface Till { shut(): void } }\n"}},
        "Till", "base.ts:3", "global augmentation", "Desk");
}

TEST_F(MutationSafety, ModuleLocalInterfaceWithGlobalAugmentation) {
    const Files input{
        {"base.ts", "export interface Window { launch(): void; }\n"},
        {"extra.ts", "export {};\ndeclare global { interface Window { launch(): void; } }\n"}};
    auto after = input;
    after.at("base.ts") = "export interface Panel { launch(): void; }\n";
    check(input, "Window", "base.ts:1", {}, "Panel", after, false);
}

TEST_F(MutationSafety, UnrelatedGlobalAugmentationMember) {
    const auto extra = "export {};\ndeclare global { interface Window { launch(): void; } }\n";
    const Files input{{"base.ts", "interface Panel { launch(): void; }\n"}, {"extra.ts", extra}};
    auto after = input;
    after.at("base.ts") = "interface Panel { start(): void; }\n";
    check(input, "launch", "base.ts:1", {}, "start", after, false);
}

TEST_F(MutationSafety, ElixirSpecAlias) {
    check({{"till.ex", "defmodule Shop.Till do\n  @type t :: integer()\nend\n"},
           {"other.ex", "defmodule Other do\n  alias Shop.Till, as: Box\n"
                        "  @spec get() :: Box.t()\n  def get(), do: 1\nend\n"}},
          "t", "till.ex:2", "other.ex:3", "renamed", {}, true, std::nullopt, {}, false, false,
          false);
}

TEST_F(MutationSafety, ElixirMacroAlias) {
    check({{"till.ex", "defmodule Shop.Till do\n  def open(), do: 1\nend\n"},
           {"library.ex", "defmodule Library do\n  defmacro __using__(_) do\n"
                          "    quote do\n      alias Shop.Till, as: Box\n    end\n  end\nend\n"},
           {"other.ex", "defmodule Other do\n  use Library\n  def get(), do: Box.open()\nend\n"}},
          "open", "till.ex:2", "other.ex:");
}

TEST_F(MutationSafety, DartExtension) {
    check({{"till.dart", "class Till {}\nextension Things on Till {}\n"}}, "Till", "till.dart:1",
          "till.dart:2", "Counter", {}, true, std::nullopt, {}, false, false, false);
}

TEST_F(MutationSafety, GraphqlExtension) {
    check({{"till.graphql", "type Till { id: ID }\nextend type Till { size: Int }\n"}}, "Till",
          "till.graphql:1", "till.graphql:2", "Counter", {}, true, std::nullopt, {}, false, false,
          false);
}

TEST_F(MutationSafety, ClojureExtendType) {
    check({{"till.clj", "(ns till)\n(defrecord Till [id])\n"
                        "(extend-type Till Object (toString [x] \"Till\"))\n"}},
          "Till", "till.clj:2", "till.clj:3", "Counter", {}, true, std::nullopt, {}, false, false,
          false);
}

TEST_F(MutationSafety, CppSpecialization) {
    check({{"till.cpp", "template<class T> struct Till {};\n"
                        "template<> struct Till<int> {};\n"}},
          "Till", "till.cpp:1", "till.cpp:2", "Counter", {}, true, std::nullopt, {}, false, false,
          false);
}

TEST_F(MutationSafety, WriteTargetTypescript) {
    for (const auto* word :
         {"await",    "break",   "case",       "catch",     "class",    "const",    "continue",
          "debugger", "default", "delete",     "do",        "else",     "enum",     "export",
          "extends",  "false",   "finally",    "for",       "function", "if",       "implements",
          "import",   "in",      "instanceof", "interface", "let",      "new",      "null",
          "package",  "private", "protected",  "public",    "return",   "static",   "super",
          "switch",   "this",    "throw",      "true",      "try",      "typeof",   "var",
          "void",     "while",   "with",       "yield",     "eval",     "arguments"}) {
        SCOPED_TRACE(word);
        check({{"a.ts", "export function fetch() {}\n"}}, "fetch", "a.ts:1", "is reserved", word,
              {}, false);
    }
    check({{"a.ts", "export class Till { fetch() {} }\n"}}, "fetch", "a.ts:1", {}, "class",
          {{"a.ts", "export class Till { class() {} }\n"}}, false);
    for (const auto* word : {"eval", "arguments"}) {
        SCOPED_TRACE(word);
        check({{"a.ts", "export class Till { fetch() {} }\n"}}, "fetch", "a.ts:1", {}, word,
              {{"a.ts", std::string("export class Till { ") + word + "() {} }\n"}}, false);
        check({{"a.ts", "function fetch() {}\n"}}, "fetch", "a.ts:1", {}, word,
              {{"a.ts", std::string("function ") + word + "() {}\n"}}, false);
    }
    check({{"a.ts", "function* fetch() {}\n"}}, "fetch", "a.ts:1", "a.ts:1", "yield", {}, false);
}

TEST_F(MutationSafety, WriteTargetRust) {
    const std::string manifest = "[package]\nname = \"till\"\nversion = \"0.1.0\"\nedition = \"";
    const auto files = [&](const char* edition, const char* name) -> Files {
        return {{"Cargo.toml", manifest + edition + "\"\n"},
                {"src/lib.rs", std::string("pub fn ") + name + "() {}\n"}};
    };
    for (const auto* word :
         {"_",      "abstract", "as",    "async",  "await", "become", "box",     "break",
          "const",  "continue", "crate", "do",     "dyn",   "else",   "enum",    "extern",
          "false",  "final",    "fn",    "for",    "gen",   "if",     "impl",    "in",
          "let",    "loop",     "macro", "match",  "mod",   "move",   "mut",     "override",
          "priv",   "pub",      "ref",   "return", "self",  "Self",   "static",  "struct",
          "super",  "trait",    "true",  "try",    "type",  "typeof", "unsafe",  "unsized",
          "use",    "virtual",  "where", "while",  "yield", "r#_",    "r#crate", "r#self",
          "r#Self", "r#super"}) {
        SCOPED_TRACE(word);
        const auto why = std::string_view(word).starts_with("r#")
                             ? "cannot be a Rust raw identifier"
                             : "is reserved";
        check(files("2024", "fetch"), "fetch", "src/lib.rs:1", why, word, {}, false);
    }
    for (const auto* word : {"union", "gen", "r#type"}) {
        SCOPED_TRACE(word);
        check(files("2021", "fetch"), "fetch", "src/lib.rs:1", {}, word, files("2021", word),
              false);
    }
}

TEST_F(MutationSafety, WriteTargetTypescriptDefaultReexport) {
    const std::string text = "export { default } from './a';\n";
    prepare({{"a.ts", "export default function fetch() {}\n"}, {"b.ts", text}});
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    const auto* language = snap->languages().find("typescript");
    ASSERT_NE(language, nullptr);
    for (const auto* replacement : {"default as open", "default as eval", "default as arguments"}) {
        std::vector<edit::TextEdit> edits{{9, 16, replacement}};
        const auto reason = indexer::rename_targets(*language, "b.ts", text, edits, 0, {});
        EXPECT_FALSE(reason) << (reason ? reason->message() : "");
        EXPECT_EQ(edit::apply_edits(text, edits),
                  std::string("export { ") + replacement + " } from './a';\n");
    }
    for (const auto* replacement : {"other as open", "default as open extra", "default as"}) {
        std::vector<edit::TextEdit> edits{{9, 16, replacement}};
        EXPECT_TRUE(indexer::rename_targets(*language, "b.ts", text, edits, 0, {}));
    }
}

TEST_F(MutationSafety, WriteTargetTypescriptStrictBindings) {
    prepare({{"a.ts", "export {};\n"}});
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    const auto* language = snap->languages().find("typescript");
    ASSERT_NE(language, nullptr);
    for (const auto* source :
         {"export const total = 1;", "export function f(total: number) {}",
          "export const { total } = obj;", "export const { total = 1 } = obj;",
          "export function f({ total = 1 }) {}", "export const f = total => 1;",
          "export class total {}", "export function f(xs) { for (const total of xs) {} }",
          "export {}; for (const total of [1]) {}", "export {}; for (const total in obj) {}",
          "export {}; for (const [total] of xs) {}",
          "export {}; for (const { value: total } of xs) {}", "export {}; try {} catch (total) {}",
          "import { value as total } from './b';"}) {
        const std::string text = source;
        SCOPED_TRACE(text);
        const auto begin = static_cast<std::uint32_t>(text.find("total"));
        for (const auto* word : {"eval", "arguments"}) {
            std::vector<edit::TextEdit> edits{{begin, begin + 5, word}};
            const auto reason = indexer::rename_targets(*language, "a.ts", text, edits, 0, {});
            ASSERT_TRUE(reason) << word;
            EXPECT_NE(reason->reason.find("is reserved"), std::string::npos) << reason->message();
        }
    }
    for (const auto* source :
         {"export {}; total();", "export { total };", "export function f(x = total) {}",
          "export {}; for (const x of total) {}", "export {}; for (const x in total) {}",
          "export {}; for (const x of obj.total) {}", "export {}; const { x = total } = obj;",
          "export {}; const f = () => total;"}) {
        const std::string text = source;
        SCOPED_TRACE(text);
        const auto begin = static_cast<std::uint32_t>(text.find("total"));
        for (const auto* word : {"eval", "arguments"}) {
            std::vector<edit::TextEdit> edits{{begin, begin + 5, word}};
            const auto reason = indexer::rename_targets(*language, "a.ts", text, edits, 0, {});
            EXPECT_FALSE(reason) << (reason ? reason->message() : "");
        }
    }
}

TEST_F(MutationSafety, WriteTargetJava) {
    for (const auto* word :
         {"_",       "abstract",   "assert",   "boolean",    "break",   "byte",
          "case",    "catch",      "char",     "class",      "const",   "continue",
          "default", "do",         "double",   "else",       "enum",    "extends",
          "false",   "final",      "finally",  "float",      "for",     "goto",
          "if",      "implements", "import",   "instanceof", "int",     "interface",
          "long",    "native",     "new",      "null",       "package", "permits",
          "private", "protected",  "public",   "record",     "return",  "sealed",
          "short",   "static",     "strictfp", "super",      "switch",  "synchronized",
          "this",    "throw",      "throws",   "transient",  "true",    "try",
          "var",     "void",       "volatile", "while",      "yield"}) {
        SCOPED_TRACE(word);
        const auto why =
            std::string_view("permits record sealed var yield").find(word) != std::string_view::npos
                ? "cannot be a Java type identifier"
                : "is reserved";
        check({{"Till.java", "class Till {}\n"}}, "Till", "Till.java:1", why, word, {}, false);
    }
    check({{"Till.java", "class Till { void fetch() {} void use() { fetch(); } }\n"}}, "fetch",
          "Till.java:1", "unqualified", "yield", {}, false);
    check({{"Till.java", "class Till { void fetch() {} }\n"}}, "fetch", "Till.java:1", {}, "yield",
          {{"Till.java", "class Till { void yield() {} }\n"}}, false);
}

// The file of a public one goes along (rename_own_file.hpp).
TEST_F(MutationSafety, WriteTargetJavaFilename) {
    for (const std::string& declared :
         std::initializer_list<std::string>{"class @@ {}", "interface @@ {}", "enum @@ { ONE }",
                                            "record @@(int total) {}", "@interface @@ {}"}) {
        SCOPED_TRACE(declared);
        const auto named = [&](const std::string& name) {
            return "public " + std::string(declared).replace(declared.find("@@"), 2, name) + "\n";
        };
        check({{"src/Till.java", named("Till")}}, "Till", "src/Till.java:1", {}, "Counter",
              {{"src/Counter.java", named("Counter")}}, false);
    }
    check({{"Till.java", "class Till {}\n"}}, "Till", "Till.java:1", {}, "Counter",
          {{"Till.java", "class Counter {}\n"}}, false);
    check({{"Till.java", "public class Till { public class Panel {} }\n"}}, "Panel", "Till.java:1",
          {}, "Counter", {{"Till.java", "public class Till { public class Counter {} }\n"}}, false);
}

TEST_F(MutationSafety, WriteTargetCsharp) {
    const Files input{{"Till.cs", "class Till { void Fetch() {} }\n"}};
    for (const auto* word :
         {"abstract", "as",         "base",    "bool",     "break",     "byte",     "case",
          "catch",    "char",       "checked", "class",    "const",     "continue", "decimal",
          "default",  "delegate",   "do",      "double",   "else",      "enum",     "event",
          "explicit", "extern",     "false",   "finally",  "fixed",     "float",    "for",
          "foreach",  "goto",       "if",      "implicit", "in",        "int",      "interface",
          "internal", "is",         "lock",    "long",     "namespace", "new",      "null",
          "object",   "operator",   "out",     "override", "params",    "private",  "protected",
          "public",   "readonly",   "ref",     "return",   "sbyte",     "sealed",   "short",
          "sizeof",   "stackalloc", "static",  "string",   "struct",    "switch",   "this",
          "throw",    "true",       "try",     "typeof",   "uint",      "ulong",    "unchecked",
          "unsafe",   "ushort",     "using",   "virtual",  "void",      "volatile", "while"}) {
        SCOPED_TRACE(word);
        check(input, "Fetch", "Till.cs:1", "is reserved", word, {}, false);
    }
    for (const auto* word : {"from", "record", "@class"}) {
        SCOPED_TRACE(word);
        check(input, "Fetch", "Till.cs:1", {}, word,
              {{"Till.cs", std::string("class Till { void ") + word + "() {} }\n"}}, false);
    }
    check({{"Till.cs", "class Till { void @class() {} void Use() { @class(); } }\n"}}, "@class",
          "Till.cs:1", {}, "Fetch",
          {{"Till.cs", "class Till { void Fetch() {} void Use() { Fetch(); } }\n"}}, false);
}

TEST_F(MutationSafety, WriteTargetQualifiedDelete) {
    const std::string other = "class Shop:\n    class Till:\n        def open(self): pass\n";
    ASSERT_NO_FATAL_FAILURE(
        prepare({{"a.py", "class Till:\n    def open(self): pass\n    def leave(self): pass\n"},
                 {"b.py", other}}));
    const auto request = R"({"handle":"Till.open","op":"delete","apply":true})";
    const auto first = call("edit_symbol", request);
    ASSERT_TRUE(first.text.starts_with("status: applied\n")) << first.text;
    const std::string remained = "class Till:\n    def leave(self): pass\n";
    const Files expected{{"a.py", remained}, {"b.py", other}};
    EXPECT_EQ(bytes(), expected);
    const auto immediate = call("edit_symbol", request);
    EXPECT_FALSE(immediate.text.starts_with("status: applied\n")) << immediate.text;
    EXPECT_EQ(bytes(), expected);
    events_->add(repo(), "a.py");
    warm();
    for (const auto* retry : {request, R"({"handle":"Till::open","op":"delete","apply":true})",
                              R"({"handle":"b.py:Till.open","op":"delete","apply":true})"}) {
        const auto second = call("edit_symbol", retry);
        EXPECT_TRUE(second.text.starts_with("status: not_found\n")) << second.text;
        EXPECT_EQ(bytes(), expected);
    }
}

} // namespace
} // namespace ulsp::test
