// `Repo.create()` where `Repo` is a class of another file: the static method's
// declared result types the variable, so `made.cached().put()` is certain.
// Where the name may be a variable instead (a local, a field, an inherited
// field, a static import), a variable wins in Java: nothing about the class
// is certain then.
#include "../project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

// `Other` has the members `Repo` has, so a wrong reading still finds a target.
Files project(std::string app) {
    return {{"src/shop/Repo.java", "package shop;\npublic class Repo {\n"
                                   "  public static Repo create() { return new Repo(); }\n"
                                   "  public Cache cached() { return new Cache(); }\n}\n"},
            {"src/shop/Other.java", "package shop;\npublic class Other {\n"
                                    "  public static Other create() { return new Other(); }\n"
                                    "  public Store cached() { return new Store(); }\n}\n"},
            {"src/shop/Cache.java", "package shop;\npublic class Cache { public void put() {} }\n"},
            {"src/shop/Store.java", "package shop;\npublic class Store { public void put() {} }\n"},
            {"src/shop/Base.java",
             "package shop;\npublic class Base { protected Other Repo = new Other(); }\n"},
            {"src/shop/Holder.java",
             "package shop;\npublic class Holder { public static Other Repo = new Other(); }\n"},
            {"src/shop/App.java", std::move(app)}};
}

const std::string kCall = "var made = Repo.create(); made.cached().put(); }\n";

TEST(StaticReceivers, AClassOfAnotherFileTypesWhatItsStaticMethodReturns) {
    const auto found =
        edges(project("package shop;\nclass App {\n  void run() { " + kCall + "}\n"));
    for (const auto* line :
         {"src/shop/App.java:App.run -calls[resolved]-> src/shop/Repo.java:Repo.create",
          "src/shop/App.java:App.run -calls[resolved]-> src/shop/Repo.java:Repo.cached",
          "src/shop/App.java:App.run -calls[resolved]-> src/shop/Cache.java:Cache.put"}) {
        EXPECT_NE(found.find(std::string(line) + "\n"), std::string::npos) << line << "\n" << found;
    }
}

TEST(StaticReceivers, AVariableOfTheClassesNameIsNeverTheClass) {
    const std::map<std::string, std::string> shadows{
        {"local",
         "package shop;\nclass App {\n  void run() { Other Repo = new Other(); " + kCall + "}\n"},
        {"parameter", "package shop;\nclass App {\n  void run(Other Repo) { " + kCall + "}\n"},
        {"field", "package shop;\nclass App {\n  Other Repo;\n  void run() { " + kCall + "}\n"},
        {"inherited", "package shop;\nclass App extends Base {\n  void run() { " + kCall + "}\n"},
        {"static import",
         "package shop;\nimport static shop.Holder.Repo;\nclass App {\n  void run() { " + kCall +
             "}\n"},
        {"inherited, the class imported",
         "package shop;\nimport shop.Repo;\nclass App extends Base {\n  void run() { " + kCall +
             "}\n"},
        {"outer field", "package shop;\nclass Outer {\n  Other Repo;\n  class App {\n"
                        "    void run() { " +
                            kCall + "  }\n}\n"},
    };
    for (const auto& [shadow, app] : shadows) {
        SCOPED_TRACE(shadow);
        const auto found = edges(project(app));
        for (const auto* target :
             {"src/shop/Repo.java:Repo.create", "src/shop/Repo.java:Repo.cached",
              "src/shop/Cache.java:Cache.put"}) {
            for (const auto* certain : {" -calls[resolved]-> ", " -calls[heuristic]-> "}) {
                EXPECT_EQ(found.find(certain + std::string(target)), std::string::npos)
                    << target << "\n"
                    << found;
            }
        }
    }
}

TEST(StaticReceivers, AStaticImportOfOnlyAMethodLeavesTheClass) {
    // `import static shop.Methods.Repo;` brings in the method `Repo()`, no
    // variable: `Repo.create()` is still the class's (JLS 6.5.2).
    auto files = project("package shop;\nimport shop.Repo;\nimport static shop.Methods.Repo;\n"
                         "class App {\n  void run() { " +
                         kCall + "}\n");
    files.emplace("src/shop/Methods.java", "package shop;\npublic class Methods {\n"
                                           "  public static Other Repo() { return null; }\n}\n");
    const auto found = edges(files);
    for (const auto* line :
         {"src/shop/App.java:App.run -calls[resolved]-> src/shop/Repo.java:Repo.create",
          "src/shop/App.java:App.run -calls[resolved]-> src/shop/Cache.java:Cache.put"}) {
        EXPECT_NE(found.find(std::string(line) + "\n"), std::string::npos) << line << "\n" << found;
    }
}

TEST(StaticReceivers, AnUnindexedStaticImportMayBeAVariable) {
    const auto found = edges(project("package shop;\nimport shop.Repo;\n"
                                     "import static far.away.Holder.Repo;\nclass App {\n"
                                     "  void run() { " +
                                     kCall + "}\n"));
    for (const auto* target : {"src/shop/Repo.java:Repo.create", "src/shop/Cache.java:Cache.put"}) {
        EXPECT_EQ(found.find(std::string(" -calls[resolved]-> ") + target), std::string::npos)
            << target << "\n"
            << found;
    }
}

// The same shape in the other languages that call a static member on a class's
// name: a factory of another file's class, then a member of what it returns.
struct Sibling {
    std::string language;
    Files files;
    std::string put; // the certain edge to the returned type's member
};

class StaticFactories : public ::testing::TestWithParam<Sibling> {};

TEST_P(StaticFactories, TypeWhatTheyReturn) {
    const auto& s = GetParam();
    const auto found = edges(s.files);
    EXPECT_NE(found.find(s.put + "\n"), std::string::npos) << s.put << "\n" << found;
}

INSTANTIATE_TEST_SUITE_P(
    Languages, StaticFactories,
    ::testing::Values(
        Sibling{"csharp",
                {{"Data/Repo.cs", "namespace Shop.Data {\npublic class Repo {\n"
                                  "  public static Repo Create() => new Repo();\n"
                                  "  public Cache Cached() => new Cache();\n}\n"
                                  "public class Cache { public void Put() {} }\n"
                                  "public class Store { public void Put() {} }\n}\n"},
                 {"App.cs", "using Shop.Data;\nnamespace Shop {\nclass App {\n"
                            "  void Run() { var made = Repo.Create(); made.Cached().Put(); "
                            "Store s = null; s.Put(); }\n}\n}\n"}},
                "App.cs:Shop.App.Run -calls[resolved]-> Data/Repo.cs:Shop.Data.Cache.Put"},
        Sibling{"kotlin",
                {{"src/shop/data/Repo.kt",
                  "package shop.data\nclass Repo {\n  companion object {\n"
                  "    fun create(): Repo = Repo()\n  }\n  fun cached(): Cache = Cache()\n}\n"
                  "class Cache { fun put() {} }\nclass Store { fun put() {} }\n"},
                 {"src/shop/App.kt", "package shop\nimport shop.data.Repo\n"
                                     "fun run() {\n  val made = Repo.create()\n"
                                     "  made.cached().put()\n}\n"}},
                "src/shop/App.kt:run -calls[resolved]-> src/shop/data/Repo.kt:Cache.put"},
        Sibling{
            "typescript",
            {{"src/repo.ts", "export class Cache { put(): void {} }\n"
                             "export class Store { put(): void {} }\n"
                             "export class Repo {\n  static create(): Repo { return new Repo(); }\n"
                             "  cached(): Cache { return new Cache(); }\n}\n"},
             {"src/app.ts", "import { Repo } from \"./repo\";\n"
                            "export function run() {\n  const made = Repo.create();\n"
                            "  made.cached().put();\n}\n"}},
            "src/app.ts:run -calls[resolved]-> src/repo.ts:Cache.put"}),
    [](const auto& param_info) { return param_info.param.language; });

TEST(StaticReceivers, AKotlinPropertyOfTheClassesNameIsNeverTheClass) {
    // A property of an implicit receiver comes before an imported class.
    const auto found = edges(
        {{"src/shop/data/Repo.kt",
          "package shop.data\nclass Repo {\n  companion object {\n"
          "    fun create(): Repo = Repo()\n  }\n  fun cached(): Cache = Cache()\n}\n"
          "class Other {\n  fun create(): Other = Other()\n  fun cached(): Store = Store()\n}\n"
          "open class Base { val Repo: Other = Other() }\n"
          "class Cache { fun put() {} }\nclass Store { fun put() {} }\n"},
         {"src/shop/App.kt", "package shop\nimport shop.data.Repo\nimport shop.data.Base\n"
                             "class App : Base() {\n  fun run() {\n    val made = Repo.create()\n"
                             "    made.cached().put()\n  }\n}\n"}});
    for (const auto* target :
         {"src/shop/data/Repo.kt:Repo.create", "src/shop/data/Repo.kt:Repo.cached",
          "src/shop/data/Repo.kt:Cache.put"}) {
        EXPECT_EQ(found.find(std::string(" -calls[resolved]-> ") + target), std::string::npos)
            << target << "\n"
            << found;
    }
}

} // namespace
