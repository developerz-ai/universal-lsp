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

} // namespace
} // namespace ulsp::test
