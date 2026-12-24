// Which files are the roots of crates, and which crate a name is, as the workspace's
// Cargo.toml files have it (resolve/cargo_crates.hpp, ADR 0026).
#include "../../analysis/src/resolve/cargo_crates.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using resolve::CargoCrates;

/// A workspace: its manifests by path, and the files it has.
struct Workspace {
    Workspace(const std::map<std::string, std::string>& manifests,
              const std::vector<std::string>& paths) {
        for (const auto& path : paths) {
            files.add(path);
        }
        for (const auto& [path, text] : manifests) {
            const auto set = cargo.set(path, text);
            EXPECT_TRUE(set) << path << ": " << set.error().what();
        }
    }

    /// The root files, in path order.
    std::string roots() {
        std::vector<std::string> out;
        for (resolve::FileId f = 0; f < files.end(); ++f) {
            if (cargo.is_root(f)) {
                out.emplace_back(files.path(f));
            }
        }
        std::ranges::sort(out);
        std::string line;
        for (const auto& path : out) {
            line += path + " ";
        }
        return line;
    }

    /// What `name` is to `file`: its roots, `outside`, or `unknown`; `?` in doubt.
    std::string named(const std::string& file, const std::string& name) {
        std::vector<resolve::FileId> roots;
        if (const auto id = files.find(file); id && cargo.is_root(*id)) {
            roots.push_back(*id);
        }
        const auto crate = cargo.named(file, roots, name);
        std::string out = crate.doubt ? "? " : "";
        for (const auto root : crate.roots) {
            out += std::string(files.path(root)) + " ";
        }
        return crate.roots.empty() ? out + (crate.known ? "outside" : "unknown") : out;
    }

    resolve::FileSet files;
    CargoCrates cargo{files};
};

const std::string kNew = "[package]\nname = \"my-app\"\nedition = \"2021\"\n";

TEST(CargoTargets, AreDeclaredOrDiscovered) {
    const std::vector<std::string> files{
        "src/lib.rs",          "src/main.rs",      "src/util.rs",     "src/bin/tool.rs",
        "src/bin/big/main.rs", "src/bin/big/x.rs", "tests/a.rs",      "tests/it/main.rs",
        "tests/common/mod.rs", "examples/e.rs",    "benches/b.rs",    "build.rs",
        "src/core.rs",         "tools/run.rs",     "examples/e2/x.rs"};

    struct Case {
        std::string manifest;
        std::string roots;
    };

    const std::string discovered = "benches/b.rs build.rs examples/e.rs src/bin/big/main.rs "
                                   "src/bin/tool.rs src/lib.rs src/main.rs tests/a.rs "
                                   "tests/it/main.rs ";
    const std::string old = "[package]\nname = \"my-app\"\n";
    const std::vector<Case> cases{
        {kNew, discovered},
        {old, discovered},
        {kNew + "[lib]\npath = \"src/core.rs\"\n[[bin]]\nname = \"run\"\npath = \"tools/run.rs\"\n",
         "benches/b.rs build.rs examples/e.rs src/bin/big/main.rs src/bin/tool.rs src/core.rs "
         "src/main.rs tests/a.rs tests/it/main.rs tools/run.rs "},
        // Declaring one by hand turned discovery off in 2015, and `autobins` does now.
        {old + "[[bin]]\nname = \"tool\"\n",
         "benches/b.rs build.rs examples/e.rs src/bin/tool.rs src/lib.rs tests/a.rs "
         "tests/it/main.rs "},
        {kNew + "autobins = false\nautotests = false\nautobenches = false\nautoexamples = false\n"
                "[[bin]]\nname = \"my-app\"\n[[test]]\nname = \"it\"\n",
         "build.rs src/lib.rs src/main.rs tests/it/main.rs "},
        {kNew + "autolib = false\nbuild = false\nautobins = false\nautotests = false\n"
                "autobenches = false\nautoexamples = false\n",
         ""},
        {kNew + "build = \"tools/run.rs\"\nautobins = false\nautotests = false\n"
                "autobenches = false\nautoexamples = false\n",
         "src/lib.rs tools/run.rs "},
        {"[workspace]\nmembers = [\"a\"]\n", ""},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.manifest);
        EXPECT_EQ(Workspace({{"Cargo.toml", c.manifest}}, files).roots(), c.roots);
    }
}

TEST(CargoNames, FollowEveryWayToNameACrate) {
    const std::vector<std::string> files{
        "app/src/lib.rs",  "app/src/main.rs",  "app/build.rs",   "app/tests/t.rs",
        "core/src/lib.rs", "other/src/lib.rs", "gen/src/gen.rs", "vendor/log/src/lib.rs"};
    const auto package = [](const std::string& name) {
        return "[package]\nname = \"" + name + "\"\nedition = \"2021\"\n";
    };
    const auto names = [&](const std::string& root, const std::string& app) {
        return Workspace(
            {{"Cargo.toml", root},
             {"app/Cargo.toml", package("my-app") + app},
             {"core/Cargo.toml", package("my-core")},
             {"other/Cargo.toml", package("other")},
             {"gen/Cargo.toml", package("gen") + "[lib]\nname = \"made\"\npath = \"src/gen.rs\"\n"},
             {"vendor/log/Cargo.toml", package("log")}},
            files);
    };

    struct Case {
        std::string root;
        std::string app;
        std::string file;
        std::string name;
        std::string want;
    };

    const std::string plain = "[workspace]\nmembers = [\"app\", \"core\"]\n";
    const std::string dep = "[dependencies]\n";
    const std::string lib = "app/src/lib.rs";
    const std::string core = "core/src/lib.rs ";
    const std::vector<Case> cases{
        // Its own library, to every target but the build script.
        {plain, "", "app/src/main.rs", "my_app", "app/src/lib.rs "},
        {plain, "", "app/tests/t.rs", "my_app", "app/src/lib.rs "},
        {plain, "", "app/build.rs", "my_app", "unknown"},
        // A path, in each spelling, table and place.
        {plain, dep + "my-core = { path = \"../core\" }\n", lib, "my_core", core},
        {plain, dep + "[dependencies.my-core]\npath = \"../core\"\n", lib, "my_core", core},
        {plain, "[dev-dependencies]\nmy-core = { path = \"../core\" }\n", "app/tests/t.rs",
         "my_core", core},
        {plain, "[target.'cfg(unix)'.dependencies]\nmy-core = { path = \"../core\" }\n", lib,
         "my_core", core},
        {plain, dep + "my-core = { path = \"../core\", optional = true }\n", lib, "my_core", core},
        {plain, "[build-dependencies]\nmy-core = { path = \"../core\" }\n", "app/build.rs",
         "my_core", core},
        {plain, "[build-dependencies]\nmy-core = { path = \"../core\" }\n", lib, "my_core",
         "unknown"},
        {plain, dep + "my-core = { path = \"../core\" }\n", "app/build.rs", "my_core", "unknown"},
        // The name in code: the library's own, or the one the manifest gives it.
        {plain, dep + "gen = { path = \"../gen\" }\n", lib, "made", "gen/src/gen.rs "},
        {plain, dep + "gen = { path = \"../gen\" }\n", lib, "gen", "unknown"},
        {plain, dep + "k = { path = \"../core\", package = \"my-core\" }\n", lib, "k", core},
        {plain, dep + "k = { path = \"../core\", package = \"my-core\" }\n", lib, "my_core",
         "unknown"},
        // What the workspace's root says.
        {plain + "[workspace.dependencies]\nmy-core = { path = \"core\" }\n",
         dep + "my-core.workspace = true\n", lib, "my_core", core},
        {plain + "[workspace.dependencies]\nk = { path = \"core\", package = \"my-core\" }\n",
         dep + "k = { workspace = true, features = [\"x\"] }\n", lib, "k", core},
        {"[workspace]\nmembers = [\"core\"]\nexclude = [\"app\"]\n"
         "[workspace.dependencies]\nmy-core = { path = \"core\" }\n",
         dep + "my-core.workspace = true\n", lib, "my_core", "outside"},
        // Not here: a registry's, one no path leads to, one nobody names.
        {plain, dep + "my-core = \"1\"\n", lib, "my_core", "outside"},
        {plain, dep + "serde-json = \"1\"\n", lib, "serde_json", "outside"},
        {plain, dep + "x = { path = \"../../x\" }\n", lib, "x", "outside"},
        {plain, "", lib, "my_core", "unknown"},
        // Which of two it is: a patch's version, or the target built for, says.
        {plain + "[patch.crates-io]\nlog = { path = \"vendor/log\" }\n", dep + "log = \"0.4\"\n",
         lib, "log", "? vendor/log/src/lib.rs "},
        {plain,
         "[target.'cfg(unix)'.dependencies]\nk = { path = \"../core\", package = \"my-core\" }\n"
         "[target.'cfg(windows)'.dependencies]\nk = { path = \"../other\", package = \"other\" }\n",
         lib, "k", "? core/src/lib.rs other/src/lib.rs "},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.root + c.app + "\n" + c.file + " " + c.name);
        EXPECT_EQ(names(c.root, c.app).named(c.file, c.name), c.want);
    }
}

TEST(CargoNames, AnEditionIsThePackagesOrTheWorkspaces) {
    const std::vector<std::string> files{"a/src/lib.rs"};

    struct Case {
        std::string root;
        std::string package;
        int edition;
    };

    const std::string head = "[package]\nname = \"a\"\n";
    const std::vector<Case> cases{
        {"[workspace]\n", head, 2015},
        {"[workspace]\n", head + "edition = \"2024\"\n", 2024},
        {"[workspace]\n[workspace.package]\nedition = \"2018\"\n",
         head + "edition.workspace = true\n", 2018},
        {"[workspace]\n", head + "edition.workspace = true\n", 0},
        {"[package]\nname = \"up\"\n", head + "edition = { workspace = true }\n", 0},
    };
    for (const auto& c : cases) {
        SCOPED_TRACE(c.root + c.package);
        Workspace ws({{"Cargo.toml", c.root}, {"a/Cargo.toml", c.package}}, files);
        const std::vector<resolve::FileId> roots{*ws.files.find("a/src/lib.rs")};
        EXPECT_EQ(ws.cargo.edition("a/src/lib.rs", roots), c.edition);
    }
}

TEST(CargoManifests, OnlyAChangeOfWhatIsReadIsOne) {
    Workspace ws({{"Cargo.toml", kNew + "version = \"0.1.0\"\n"}}, {"src/lib.rs"});
    EXPECT_FALSE(ws.cargo.set("Cargo.toml", kNew + "version = \"0.2.0\"\n").value());
    EXPECT_TRUE(ws.cargo.set("Cargo.toml", kNew + "[lib]\nname = \"x\"\n").value());
}

TEST(CargoManifests, OneThatDoesNotReadDecidesNothing) {
    Workspace ws({{"Cargo.toml", kNew}}, {"src/lib.rs", "src/main.rs"});
    EXPECT_EQ(ws.named("src/main.rs", "my_app"), "src/lib.rs ");
    const auto set = ws.cargo.set("Cargo.toml", "[package\nname = 1");
    ASSERT_FALSE(set);
    EXPECT_NE(std::string(set.error().what()).find("Cargo.toml"), std::string::npos);
    EXPECT_EQ(ws.named("src/main.rs", "my_app"), "unknown");
    EXPECT_FALSE(ws.cargo.packaged("src/main.rs"));
}

TEST(CargoManifests, AFileThatComesLaterIsATarget) {
    Workspace ws({{"Cargo.toml", kNew}}, {"src/main.rs"});
    EXPECT_EQ(ws.named("src/main.rs", "my_app"), "outside");
    ws.files.add("src/lib.rs");
    ws.cargo.files_changed();
    EXPECT_EQ(ws.named("src/main.rs", "my_app"), "src/lib.rs ");
}

} // namespace
