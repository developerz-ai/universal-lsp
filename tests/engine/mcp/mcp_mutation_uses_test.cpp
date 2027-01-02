#include "analysis/parse/time_limit.hpp"
#include "index/mutation_safety.hpp"
#include "mutation_safety.hpp"

namespace ulsp::test {
namespace {

TEST_F(MutationSafety, IncludedCStatic) {
    check({{"impl.c", "static int fetch(void) { return 1; }\n"},
           {"driver.c", "#include \"impl.c\"\nint run(void) { return fetch(); }\n"}},
          "fetch", "impl.c:1", "driver.c:", "renamed", {}, true, std::nullopt, {}, true);
}

TEST_F(MutationSafety, IncludedCStaticFromCpp) {
    check({{"impl.c", "static int fetch(void) { return 1; }\n"},
           {"driver.cpp", "#include \"impl.c\"\nint run() { return fetch(); }\n"}},
          "fetch", "impl.c:1", "driver.cpp:");
}

TEST_F(MutationSafety, IncludedCStaticBehindABlank) {
    check({{"impl.c", "static int fetch(void) { return 1; }\n"},
           {"driver.c", "#  include \"impl.c\"\nint run(void) { return fetch(); }\n"}},
          "fetch", "impl.c:1", "driver.c:");
}

TEST_F(MutationSafety, TokenPaste) {
    check({{"macro.c", "int RM_StreamIteratorNextField(void) { return 1; }\n"
                       "#define RM_API(x) RM_ ## x\n"
                       "int run(void) { return RM_API ( StreamIteratorNextField )(); }\n"}},
          "RM_StreamIteratorNextField", "macro.c:1", "token paste");
}

TEST_F(MutationSafety, MacroMember) {
    check({{"macro.cpp", "#define MEMBERS int slot;\n"
                         "struct Till {\n#ifdef GENERATED\n    MEMBERS\n#else\n"
                         "    int slot;\n#endif\n};\nint get(Till& t) { return t.slot; }\n"}},
          "slot", "macro.cpp:6", "macro member");
}

TEST_F(MutationSafety, SwiftProjection) {
    check({{"View.swift", "struct Panel {\n    @Wrapped var isOpen = false\n"
                          "    var copy: Bool { $isOpen }\n}\n"}},
          "isOpen", "View.swift:2", "wrapped property");
}

TEST_F(MutationSafety, SwiftOrdinaryLoad) {
    check({{"App.swift", "func load() {}\n"}, {"Other.swift", "// load\n"}}, "load", "App.swift:1",
          {}, "fetch", {{"App.swift", "func fetch() {}\n"}, {"Other.swift", "// load\n"}}, true,
          std::nullopt, {{"App.swift", ""}, {"Other.swift", "// load\n"}});
}

TEST_F(MutationSafety, SwiftProjectionOtherFile) {
    check({{"View.swift", "struct Panel {\n    @Wrapped var isOpen = false\n}\n"},
           {"Use.swift", "func use(panel: Panel) { let copy = panel.$isOpen }\n"}},
          "isOpen", "View.swift:2", "wrapped property");
}

TEST_F(MutationSafety, SwiftBacking) {
    check({{"View.swift", "struct Panel {\n    @Wrapped var isOpen = false\n"
                          "    var copy: Bool { _isOpen.wrappedValue }\n}\n"}},
          "isOpen", "View.swift:2", "wrapped property");
}

// SwiftUI has a wrapper on every second property. Where nothing writes `$isOpen` or `_isOpen` it is
// one like any other.
TEST_F(MutationSafety, SwiftState) {
    const std::string head = "import SwiftUI\nstruct Panel {\n    @State var ";
    check({{"View.swift", head + "isOpen = false\n}\n"}}, "isOpen", "View.swift:3", {}, "isShown",
          {{"View.swift", head + "isShown = false\n}\n"}}, false);
}

TEST_F(MutationSafety, SwiftStateThatIsProjected) {
    check({{"View.swift", "import SwiftUI\nstruct Panel {\n    @State var isOpen = false\n"
                          "    var copy: Bool { $isOpen }\n}\n"}},
          "isOpen", "View.swift:3", "wrapped property");
}

// The wrapper declares `_isShown` too.
TEST_F(MutationSafety, SwiftStateBesideTheNameOfItsBacking) {
    check({{"View.swift", "import SwiftUI\nstruct Panel {\n    @State var isOpen = false\n"
                          "    var _isShown = true\n}\n"}},
          "isOpen", "View.swift:3", "a property wrapper would declare", "isShown", {}, false);
}

TEST_F(MutationSafety, SwiftNameOfTheBackingOfAnother) {
    check({{"View.swift", "import SwiftUI\nstruct Panel {\n    @State var isShown = false\n"
                          "    var till = true\n}\n"}},
          "till", "View.swift:4", "a property wrapper would declare", "_isShown", {}, false);
}

// Its own backing goes with it: `__isOpen` of the one, and `_isOpen` of the other, which is free by
// then.
TEST_F(MutationSafety, SwiftStateByTheNameOfItsOwnBacking) {
    const std::string head = "import SwiftUI\nstruct Panel {\n    @State var ";
    check({{"View.swift", head + "isOpen = false\n}\n"}}, "isOpen", "View.swift:3", {}, "_isOpen",
          {{"View.swift", head + "_isOpen = false\n}\n"}}, false);
}

TEST_F(MutationSafety, SwiftStateByTheNameThatItBacks) {
    const std::string head = "import SwiftUI\nstruct Panel {\n    @State var ";
    check({{"View.swift", head + "_isOpen = false\n}\n"}}, "_isOpen", "View.swift:3", {}, "isOpen",
          {{"View.swift", head + "isOpen = false\n}\n"}}, false);
}

// Of another type it is another's.
TEST_F(MutationSafety, SwiftStateBesideAnotherTypesBacking) {
    const std::string other = "struct Other {\n    var _isShown = true\n}\n";
    const std::string head = other + "struct Panel {\n    @State var ";
    check({{"View.swift", head + "isOpen = false\n}\n"}}, "isOpen", "View.swift:5", {}, "isShown",
          {{"View.swift", head + "isShown = false\n}\n"}}, false);
}

TEST_F(MutationSafety, SwiftBinding) {
    const std::string head = "import SwiftUI\nstruct Panel {\n    @Binding var ";
    check({{"View.swift", head + "isOpen: Bool\n}\n"}}, "isOpen", "View.swift:3", {}, "isShown",
          {{"View.swift", head + "isShown: Bool\n}\n"}}, false);
}

TEST_F(MutationSafety, SwiftBindingThatIsBacked) {
    check({{"View.swift", "import SwiftUI\nstruct Panel {\n    @Binding var isOpen: Bool\n}\n"},
           {"Use.swift", "extension Panel { var copy: Bool { _isOpen.wrappedValue } }\n"}},
          "isOpen", "View.swift:3", "wrapped property");
}

TEST_F(MutationSafety, PythonStub) {
    check({{"main.py", "def load():\n    return 1\n"}, {"main.pyi", "def load() -> int: ...\n"}},
          "load", "main.py:1", "main.pyi:1");
}

TEST_F(MutationSafety, PythonEntryPoint) {
    check({{"main.py", "def load():\n    return 1\n"},
           {"pyproject.toml", "[project.scripts]\nx = \"main:load\"\n"}},
          "load", "main.py:1", "pyproject.toml:2");
}

TEST_F(MutationSafety, PythonCommentedEntryPoint) {
    check({{"main.py", "def load():\n    return 1\n"},
           {"pyproject.toml", "[project.scripts] # installed commands\nx = \"main:load\"\n"}},
          "load", "main.py:1", "pyproject.toml:2");
}

TEST_F(MutationSafety, PythonPatch) {
    check({{"app.py", "x = 1\n"},
           {"checks.py", "from unittest.mock import patch\n\nwith patch(\"app.x\"):\n    pass\n"}},
          "x", "app.py:1", "checks.py:3");
}

TEST_F(MutationSafety, PythonCast) {
    check({{"app.py", "from typing import cast\nclass Till:\n    pass\n"
                      "def run(x):\n    return cast(\"Till\", x)\n"}},
          "Till", "app.py:2", "app.py:5");
}

TEST_F(MutationSafety, PythonBound) {
    check({{"app.py", "from typing import TypeVar\nclass Till:\n    pass\n"
                      "T = TypeVar(\"T\", bound = \"Till\")\n"}},
          "Till", "app.py:2", "app.py:4");
}

TEST_F(MutationSafety, UnrelatedPythonStubAndString) {
    const Files input{{"app.py", "def load():\n    return 'load'\n"},
                      {"other.pyi", "def load() -> str: ...\n"},
                      {"pyproject.toml", "[project.scripts]\nx = \"other:load\"\n"}};
    auto after = input;
    after.at("app.py") = "def renamed():\n    return 'load'\n";
    auto deleted = input;
    deleted.at("app.py").clear();
    check(input, "load", "app.py:1", {}, "renamed", after, true, std::nullopt, deleted);
}

TEST_F(MutationSafety, UnrelatedTokenPaste) {
    const Files input{{"app.c", "#define OTHER(x) other_ ## x\n"
                                "int fetch(void) { return 1; }\n"}};
    check(input, "fetch", "app.c:2", {}, "renamed",
          {{"app.c", "#define OTHER(x) other_ ## x\nint renamed(void) { return 1; }\n"}}, false);
}

// Each file of a project in C has a `#`. They were all parsed, and past 16 MiB of them no name
// could be changed at all.
TEST_F(MutationSafety, OrdinaryCIsNotParsedForIt) {
    fs::remove_all(repo());
    const std::string text = "#include <stdio.h>\n#define OTHER(x) other_ ## x\n"
                             "int fetch(void) { return 1; }\n";
    spit(repo() / "app.c", text);
    spit(repo() / "more.c", "#include <stdio.h>\nint more(void) { return 2; }\n");
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    std::vector<indexer::MutationDefinition> family;
    for (const auto& rec : snap->files()) {
        const auto& facts = rec->extracted->facts();
        for (std::uint32_t def = 0; def < facts.defs.size(); ++def) {
            if (facts.str(facts.defs.name[def]) == "fetch") {
                family.push_back({facts, def, rec->path, text});
            }
        }
    }
    ASSERT_EQ(family.size(), 1U);
    indexer::NameScan scan{.root = repo()};
    scan.most_parsed = 0;
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
}

TEST_F(MutationSafety, SwiftBackingOtherFile) {
    check({{"View.swift", "struct Panel {\n    @Wrapped var isOpen = false\n}\n"},
           {"Use.swift", "extension Panel { var copy: Bool { _isOpen.wrappedValue } }\n"}},
          "isOpen", "View.swift:2", "wrapped property");
}

TEST_F(MutationSafety, PythonCommentedGuiEntryPoint) {
    check({{"main.py", "def load():\n    return 1\n"},
           {"pyproject.toml", "[project.gui-scripts] # desktop commands\nx = 'main:load'\n"}},
          "load", "main.py:1", "pyproject.toml:2");
}

TEST_F(MutationSafety, PythonCommentedPluginEntryPoint) {
    check({{"main.py", "def load():\n    return 1\n"},
           {"pyproject.toml",
            "[project.entry-points.\"plugins#tools\"] # plugins\nx = 'main:load'\n"}},
          "load", "main.py:1", "pyproject.toml:2");
}

TEST_F(MutationSafety, MutationFamilyReadsAndParsesFileOnce) {
    fs::remove_all(repo());
    const std::string text =
        "def first():\n    return \"app.first\"\ndef second():\n    return 2\n";
    spit(repo() / "app.py", text);
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    ASSERT_EQ(snap->files().size(), 1U);
    const auto& rec = *snap->files().front();
    ASSERT_TRUE(rec.extracted);
    const auto& facts = rec.extracted->facts();
    ASSERT_EQ(facts.defs.size(), 2U);
    const std::vector<indexer::MutationDefinition> family{{facts, 0, rec.path, text},
                                                          {facts, 1, rec.path, text}};
    std::size_t reads = 0;
    indexer::NameScan scan{.root = repo()};
    scan.buffer = [&](std::string_view path) -> std::optional<std::string> {
        EXPECT_EQ(path, "app.py");
        ++reads;
        return text;
    };
    scan.most_parsed = text.size();
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
    EXPECT_EQ(reads, 1U);
    scan.most_parsed = text.size() - 1;
    const auto blocked = indexer::mutation_uses(*snap, family, scan);
    ASSERT_TRUE(blocked);
    EXPECT_EQ(blocked->reason, "mutation evidence exceeds the scan budget");
}

TEST_F(MutationSafety, SwiftEvidenceNeedsNoParsing) {
    fs::remove_all(repo());
    const std::string text = "func load() {}\n";
    spit(repo() / "App.swift", text);
    spit(repo() / "Other.swift", "// load\n");
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    std::vector<indexer::MutationDefinition> family;
    for (const auto& rec : snap->files()) {
        if (rec->path == "App.swift") {
            ASSERT_TRUE(rec->extracted);
            const auto& facts = rec->extracted->facts();
            ASSERT_EQ(facts.defs.size(), 1U);
            family.push_back({facts, 0, rec->path, text});
        }
    }
    ASSERT_EQ(family.size(), 1U);
    indexer::NameScan scan{.root = repo()};
    scan.most_parsed = 0;
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
}

TEST_F(MutationSafety, CsharpMethodNeedsNoMutationEvidenceReads) {
    fs::remove_all(repo());
    const std::string text = "class Till { public int Open() { return 1; } }\n";
    spit(repo() / "App.cs", text);
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    ASSERT_EQ(snap->files().size(), 1U);
    const auto& rec = *snap->files().front();
    ASSERT_TRUE(rec.extracted);
    const auto& facts = rec.extracted->facts();
    std::vector<indexer::MutationDefinition> family;
    for (std::uint32_t def = 0; def < facts.defs.size(); ++def) {
        if (facts.str(facts.defs.name[def]) == "Open") {
            family.push_back({facts, def, rec.path, text});
        }
    }
    ASSERT_EQ(family.size(), 1U);
    std::size_t reads = 0;
    indexer::NameScan scan{.root = repo()};
    scan.buffer = [&](std::string_view) -> std::optional<std::string> {
        ++reads;
        return text;
    };
    scan.most_parsed = 0;
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
    EXPECT_EQ(reads, 0U);
}

TEST_F(MutationSafety, CsharpTypeSkipsUnrelatedEvidenceParsing) {
    fs::remove_all(repo());
    const std::string text = "class AuditAttribute : System.Attribute {}\n";
    spit(repo() / "App.cs", text);
    spit(repo() / "Other.cs", "class Other { int Value = 1; }\n" + std::string(1000, ' '));
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    std::vector<indexer::MutationDefinition> family;
    for (const auto& rec : snap->files()) {
        if (rec->path == "App.cs") {
            ASSERT_TRUE(rec->extracted);
            const auto& facts = rec->extracted->facts();
            ASSERT_EQ(facts.defs.size(), 1U);
            family.push_back({facts, 0, rec->path, text});
        }
    }
    ASSERT_EQ(family.size(), 1U);
    indexer::NameScan scan{.root = repo()};
    scan.most_parsed = text.size();
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
}

// The name of a type stands in thousands of files of C#, and nearly each has a `[`. Only one that
// holds `Shop.Audit` can be evidence, or the own one with `Audit<`: the others are not parsed.
TEST_F(MutationSafety, CsharpTypeIsParsedForWhereItCanBeAnAttribute) {
    fs::remove_all(repo());
    const std::string text = "namespace Shop;\npublic class Audit { public int[] Rows; }\n";
    const std::string use = "class Use { Audit Get(Audit[] all) { return all[0]; } }\n";
    spit(repo() / "App.cs", text);
    spit(repo() / "Use.cs", "using Shop;\n" + use);
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    std::vector<indexer::MutationDefinition> family;
    for (const auto& rec : snap->files()) {
        const auto& facts = rec->extracted->facts();
        for (std::uint32_t def = 0; rec->path == "App.cs" && def < facts.defs.size(); ++def) {
            if (facts.str(facts.defs.name[def]) == "Audit") {
                family.push_back({facts, def, rec->path, text});
            }
        }
    }
    ASSERT_EQ(family.size(), 1U);
    std::string now = "using Shop;\n" + use;
    indexer::NameScan scan{.root = repo()};
    scan.buffer = [&](std::string_view path) -> std::optional<std::string> {
        return path == "App.cs" ? text : now;
    };
    scan.most_parsed = 0;
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
    // However much there is of it, what it is asked about is read: there is no size past which a
    // name cannot be changed.
    scan.most_parsed = indexer::NameScan{}.most_parsed;
    const auto long_comment = "/* Shop.Audit" + std::string(std::size_t{17} << 20U, ' ') + "*/\n";
    now = "[Other]\n" + use + long_comment;
    {
        const analysis::parse::TimeLimit ample(std::chrono::minutes{5}); // under a sanitizer
        EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
    }
    for (const auto* written :
         {"[Shop.Audit]\n", "[assembly: Shop.Audit]\n", "[Other, Shop.Audit]\n",
          "[Other /* and */ ,\nShop.Audit(1)]\n", "[Shop . Audit]\n", "[Shop\n    .Audit]\n",
          "[Shop. /* ours */ Audit]\n", "[Shop/**/.Audit]\n", "[Shop. /*/ note */ Audit]\n",
          "/* a */ [Shop. /* of: /* */ Audit]\n",
          "class Mark { string s = \"/*\"; }\n[Shop. /* ours */ Audit]\n",
          "class Mark { string s = \"//\"; } [Shop.\n Audit]\n",
          "class Mark { string s = \"//\"; } [Shop. // ours\n Audit]\n",
          "[Shop. // see */\n Audit]\n", "[Shop. // a/b\n Audit]\n"}) {
        now = written + use;
        const auto blocked = indexer::mutation_uses(*snap, family, scan);
        ASSERT_TRUE(blocked) << written;
        EXPECT_EQ(blocked->reason, "attribute spelling has no proven exact edit") << written;
        EXPECT_EQ(blocked->path, "Use.cs") << written;
    }
}

TEST_F(MutationSafety, ModuleLocalMemberWithGlobalAugmentation) {
    const Files input{
        {"base.ts", "export interface Window { launch(): void; }\n"},
        {"extra.ts", "export {};\ndeclare global { interface Window { launch(): void; } }\n"}};
    auto after = input;
    after.at("base.ts") = "export interface Window { start(): void; }\n";
    check(input, "launch", "base.ts:1", {}, "start", after, false);
}

TEST_F(MutationSafety, SelectedGlobalAugmentationStillRefuses) {
    check({{"base.ts", "export {};\ndeclare global { interface Window { launch(): void; } }\n"},
           {"extra.ts", "export {};\ndeclare global { interface Window { launch(): void; } }\n"}},
          "Window", "base.ts:2", "global augmentation", "Panel");
}

TEST_F(MutationSafety, SelectedGlobalAugmentationMemberStillRefuses) {
    check({{"base.ts", "export {};\ndeclare global { interface Window { launch(): void; } }\n"},
           {"extra.ts", "export {};\ndeclare global { interface Window { launch(): void; } }\n"}},
          "launch", "base.ts:2", "global augmentation", "start");
}

// A file that adds to other global types than this one is not parsed for it.
TEST_F(MutationSafety, AnotherGlobalAugmentationIsNotParsedForIt) {
    fs::remove_all(repo());
    const std::string text = "interface Till { open(): void; }\n";
    spit(repo() / "base.ts", text);
    spit(repo() / "extra.ts",
         "export {};\ndeclare global { interface Window { open(): void; } }\n");
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    std::vector<indexer::MutationDefinition> family;
    for (const auto& rec : snap->files()) {
        const auto& facts = rec->extracted->facts();
        for (std::uint32_t def = 0; rec->path == "base.ts" && def < facts.defs.size(); ++def) {
            family.push_back({facts, def, rec->path, text});
        }
    }
    ASSERT_EQ(family.size(), 2U); // the type and its member
    indexer::NameScan scan{.root = repo()};
    scan.most_parsed = 0;
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
}

TEST_F(MutationSafety, ElixirAliasEvidenceReadsEachFileOnce) {
    fs::remove_all(repo());
    const std::string target = "defmodule Shop.Till do\n  def open(), do: 1\nend\n";
    const std::string library =
        "defmodule Library do\n  defmacro __using__(_) do\n"
        "    quote do\n      alias Shop.Till, as: Box\n    end\n  end\nend\n";
    const Files input{
        {"till.ex", target},
        {"library.ex", library},
        {"other.ex", "defmodule Other do\n  use Library\n  def get(), do: Box.open()\nend\n"}};
    for (const auto& [path, text] : input) {
        spit(repo() / path, text);
    }
    start();
    const auto snap = session_->workspace("").settle({}, std::chrono::minutes{1}).snapshot;
    ASSERT_TRUE(snap);
    std::vector<indexer::MutationDefinition> family;
    for (const auto& rec : snap->files()) {
        if (rec->path != "till.ex") {
            continue;
        }
        ASSERT_TRUE(rec->extracted);
        const auto& facts = rec->extracted->facts();
        for (std::uint32_t def = 0; def < facts.defs.size(); ++def) {
            if (facts.str(facts.defs.name[def]) == "open") {
                family.push_back({facts, def, rec->path, target});
            }
        }
    }
    ASSERT_EQ(family.size(), 1U);
    std::map<std::string, std::size_t> reads;
    indexer::NameScan scan{.root = repo()};
    scan.buffer = [&](std::string_view path) -> std::optional<std::string> {
        ++reads[std::string(path)];
        return input.at(std::string(path));
    };
    const auto blocked = indexer::mutation_uses(*snap, family, scan);
    ASSERT_TRUE(blocked);
    EXPECT_EQ(blocked->reason, "Elixir macro can inject the alias used here");
    EXPECT_EQ(blocked->path, "other.ex");
    ASSERT_EQ(reads.size(), input.size());
    for (const auto& [path, count] : reads) {
        EXPECT_EQ(count, 1U) << path;
    }
    // Same apparent alias call, but no importing macro: no injected alias is evidence.
    reads.clear();
    scan.buffer = [&](std::string_view path) -> std::optional<std::string> {
        ++reads[std::string(path)];
        if (path == "other.ex") {
            return "defmodule Other do\n  def get(), do: Box.open()\nend\n";
        }
        return input.at(std::string(path));
    };
    EXPECT_FALSE(indexer::mutation_uses(*snap, family, scan));
    for (const auto& [path, count] : reads) {
        EXPECT_EQ(count, 1U) << path;
    }
}

} // namespace
} // namespace ulsp::test
