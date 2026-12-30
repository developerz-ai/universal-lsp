// An edit of a build file: who resolves again for it. All or nobody, as what the resolver reads of
// the file is another or is not (resolve/project_config.hpp, cargo_crates.hpp, go_modules.hpp). A
// version that goes up is most of the edits these files get, and one of every pull.
#include "fresh_graph.hpp"
#include "restored.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <memory>
#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

struct Edit {
    friend void PrintTo(const Edit& edit, std::ostream* out) { *out << edit.name; }

    std::string name;
    std::string path;
    std::string before;
    std::string after;
    bool resolves_all = false;
    /// What the build file is of. The edits that say something change an edge of theirs.
    test::Project sources;
};

const test::Project kTypeScript{
    {"packages/p/src/x.ts", "export function x() {}\n"},
    {"app/a.ts", "import { x } from \"p/x\";\nimport { x as y } from \"@lib/x\";\nx();\ny();\n"}};

/// `x` of the package `p` is y.ts for a project that has met the condition `acme-src`.
std::string conditional(const std::string& condition) {
    return R"({"name": "p", "exports": {"./x": {")" + condition +
           R"(": "./src/y.ts", "default": "./src/x.ts"}}})";
}

std::string met(const std::string& condition) {
    return R"({"compilerOptions": {"customConditions": [")" + condition + R"("]}})";
}

const test::Project kConditions{{"packages/p/src/x.ts", "export function x() {}\n"},
                                {"packages/p/src/y.ts", "export function x() {}\n"},
                                {"packages/p/package.json", conditional("acme-src")},
                                {"tsconfig.json", met("acme-src")},
                                {"app/a.ts", "import { x } from \"p/x\";\nx();\n"}};
const test::Project kPhp{{"src/X.php", "<?php\nnamespace Acme;\nclass X {}\n"},
                         {"lib/X.php", "<?php\nnamespace Acme;\nclass X {}\n"},
                         {"app/a.php", "<?php\nuse Acme\\X;\nnew X();\n"}};
const test::Project kRust{{"core/src/lib.rs", "pub fn f() {}\n"},
                          {"app/src/lib.rs", "fn run() { my_core::f(); }\n"},
                          {"app/Cargo.toml", "[package]\nname = \"app\"\nedition = \"2021\"\n\n"
                                             "[dependencies]\nmy-core = { path = \"../core\" }\n"}};
const test::Project kGo{{"lib/x.go", "package lib\n\nfunc X() {}\n"},
                        {"main.go", "package main\n\nimport \"acme.io/m/lib\"\n\n"
                                    "func main() { lib.X() }\n"}};
const test::Project kC{{"inc/x.h", "int x(void);\n"},
                       {"src/a.c", "#include <x.h>\nint main(void) { return x(); }\n"}};

std::string package_json(const std::string& name, const std::string& version,
                         const std::string& target) {
    return R"({"name": ")" + name + R"(", "version": ")" + version + R"(", "exports": {"./x": ")" +
           target + R"("}, "devDependencies": {"eslint": "^)" + version + R"("}})";
}

std::string composer_json(const std::string& version, const std::string& root) {
    return R"({"require-dev": {"phpunit/phpunit": "^)" + version +
           R"("}, "autoload": {"psr-4": {"Acme\\": ")" + root + R"("}}})";
}

std::string cargo_toml(const std::string& name, const std::string& version) {
    return "[package]\nname = \"" + name + "\"\nversion = \"" + version +
           "\"\nedition = \"2021\"\n";
}

std::string tsconfig(const std::string& strict, const std::string& target) {
    return R"({"compilerOptions": {"strict": )" + strict + R"(, "paths": {"@lib/*": [")" + target +
           R"("]}}})";
}

std::string commands(const std::string& flags) {
    return R"([{"directory": ".", "file": "src/a.c", "command": "cc )" + flags +
           R"( -c src/a.c"}])";
}

std::string go_mod(const std::string& module, const std::string& version) {
    return "module " + module + "\n\nrequire github.com/x/y v" + version + "\n";
}

// A function with a list in the text: so scripts/lib/test-targets.ts can read the names.
const std::vector<Edit>& edits() {
    static const std::vector<Edit> kEdits{
        {"PackageJsonVersions", "packages/p/package.json", package_json("p", "1.0.0", "./src/x.ts"),
         package_json("p", "1.0.1", "./src/x.ts"), false, kTypeScript},
        {"PackageJsonExports", "packages/p/package.json", package_json("p", "1.0.0", "./src/y.ts"),
         package_json("p", "1.0.0", "./src/x.ts"), true, kTypeScript},
        {"PackageJsonName", "packages/p/package.json", package_json("q", "1.0.0", "./src/x.ts"),
         package_json("p", "1.0.0", "./src/x.ts"), true, kTypeScript},
        {"TsconfigStrict", "tsconfig.json", tsconfig("false", "packages/p/src/*"),
         tsconfig("true", "packages/p/src/*"), false, kTypeScript},
        {"TsconfigPaths", "tsconfig.json", tsconfig("true", "packages/q/src/*"),
         tsconfig("true", "packages/p/src/*"), true, kTypeScript},
        {"PackageJsonCondition", "packages/p/package.json", conditional("other-src"),
         conditional("acme-src"), true, kConditions},
        {"TsconfigConditions", "tsconfig.json", met("other-src"), met("acme-src"), true,
         kConditions},
        {"ComposerVersions", "composer.json", composer_json("12.0", "src/"),
         composer_json("13.0", "src/"), false, kPhp},
        {"ComposerAutoloadRoot", "composer.json", composer_json("12.0", "lib/"),
         composer_json("12.0", "src/"), true, kPhp},
        {"CargoVersion", "core/Cargo.toml", cargo_toml("my-core", "0.1.0"),
         cargo_toml("my-core", "0.1.1"), false, kRust},
        {"CargoName", "core/Cargo.toml", cargo_toml("other", "0.1.0"),
         cargo_toml("my-core", "0.1.0"), true, kRust},
        {"GoModVersion", "go.mod", go_mod("acme.io/m", "1.0.0"), go_mod("acme.io/m", "1.0.1"),
         false, kGo},
        {"GoModName", "go.mod", go_mod("acme.io/n", "1.0.0"), go_mod("acme.io/m", "1.0.0"), true,
         kGo},
        {"CompileCommandsOptimize", "compile_commands.json", commands("-O1 -Iinc"),
         commands("-O2 -Iinc"), false, kC},
        {"CompileCommandsInclude", "compile_commands.json", commands("-O1 -Iold"),
         commands("-O1 -Iinc"), true, kC},
    };
    return kEdits;
}

class BuildFileSaves : public testing::TestWithParam<Edit> {};

TEST_P(BuildFileSaves, ResolveAllOrNobody) {
    const auto& edit = GetParam();
    for (const bool restored : {false, true}) {
        SCOPED_TRACE(restored ? "restored" : "extracted");
        auto files = edit.sources;
        files[edit.path] = edit.before;
        test::ExtractedFiles extracted;
        auto graph = std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
        test::load(*graph, files, extracted);
        std::size_t sources = 0;
        for (const auto& [path, text] : files) {
            sources += graph->resolver().find(path) ? 1U : 0U;
        }
        auto kept = test::kept_of(*graph, files);
        if (restored) {
            graph = test::restored(*graph, files, extracted);
        }
        const auto before = graph->dump_edges();
        files[edit.path] = edit.after;
        test::feed(*graph, edit.path, edit.after, extracted);
        const auto resolved = graph->settle();
        for (const auto file : resolved) {
            kept.erase(std::string(graph->resolver().path(file)));
        }
        EXPECT_EQ(resolved.size(), edit.resolves_all ? sources : 0U);
        EXPECT_EQ(graph->dump_edges() != before, edit.resolves_all);
        EXPECT_EQ(test::differs(*graph, files, kept, extracted), "");
    }
}

INSTANTIATE_TEST_SUITE_P(Edits, BuildFileSaves, testing::ValuesIn(edits()),
                         [](const auto& run) { return run.param.name; });

// What does not parse is dropped, and what it was before no longer holds: neither is it nothing.
TEST(BuildFile, OneThatDoesNotParseResolvesAllAndSoDoesItsReturn) {
    auto files = kTypeScript;
    files["packages/p/package.json"] = package_json("p", "1.0.0", "./src/x.ts");
    test::ExtractedFiles extracted;
    graph::CodeGraph graph(parse::LanguageRegistry::builtin());
    test::load(graph, files, extracted);
    const auto before = graph.dump_edges();
    EXPECT_FALSE(graph.set_config("packages/p/package.json", "{ not json").has_value());
    EXPECT_EQ(graph.settle().size(), kTypeScript.size());
    EXPECT_NE(graph.dump_edges(), before);
    (void)graph.set_config("packages/p/package.json", files["packages/p/package.json"]).value();
    EXPECT_EQ(graph.settle().size(), kTypeScript.size());
    EXPECT_EQ(graph.dump_edges(), before);
}

} // namespace
