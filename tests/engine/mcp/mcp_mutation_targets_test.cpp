#include "mutation_safety.hpp"

namespace ulsp::test {
namespace {

TEST_F(MutationSafety, GoPackageCollision) {
    check({{"a.go", "package store\nfunc fetch() {}\n"}, {"b.go", "package store\nvar load = 1\n"}},
          "fetch", "a.go:2", "b.go:2", "load", {}, false);
}

TEST_F(MutationSafety, GoOtherPackage) {
    const Files input{{"store/a.go", "package store\nfunc fetch() {}\n"},
                      {"other/a.go", "package other\nvar load = 1\n"}};
    auto after = input;
    after.at("store/a.go") = "package store\nfunc load() {}\n";
    check(input, "fetch", "store/a.go:2", {}, "load", after, false);
}

TEST_F(MutationSafety, GoExportLoss) {
    check({{"go.mod", "module example.org/shop\n\ngo 1.23\n"},
           {"store/a.go", "package store\nfunc Load() {}\n"},
           {"client/a.go", "package client\nimport \"example.org/shop/store\"\n"
                           "func run() { store.Load() }\n"}},
          "Load", "store/a.go:2", "hide a Go export", "load", {}, true, "client/a.go:");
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

TEST_F(MutationSafety, GdscriptOverride) {
    check({{"base.gd", "class_name Base\nextends Node\nfunc scan():\n\treturn 1\n"},
           {"child.gd", "extends \"res://base.gd\"\nfunc scan():\n\treturn 2\n"}},
          "scan", "base.gd:3", "child.gd:");
}

TEST_F(MutationSafety, ObjcMessage) {
    check({{"Till.m", "@interface Till\n+ (int)open;\n@end\n"
                      "@implementation Till\n+ (int)open { return 1; }\n@end\n"
                      "int use(void) { return [Till open]; }\n"}},
          "open", "Till.m:5", "Till.m:");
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
          "t", "till.ex:2", "other.ex:");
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
          "till.dart:2", "Counter");
}

TEST_F(MutationSafety, GraphqlExtension) {
    check({{"till.graphql", "type Till { id: ID }\nextend type Till { size: Int }\n"}}, "Till",
          "till.graphql:1", "till.graphql:2", "Counter");
}

TEST_F(MutationSafety, ClojureExtendType) {
    check({{"till.clj", "(ns till)\n(defrecord Till [id])\n"
                        "(extend-type Till Object (toString [x] \"Till\"))\n"}},
          "Till", "till.clj:2", "till.clj:3", "Counter");
}

TEST_F(MutationSafety, CppSpecialization) {
    check({{"till.cpp", "template<class T> struct Till {};\n"
                        "template<> struct Till<int> {};\n"}},
          "Till", "till.cpp:1", "till.cpp:2", "Counter");
}

} // namespace
} // namespace ulsp::test
