// What one save costs must follow the change and what depends on it, not the
// repository. The same edits run in two generated workspaces, one ten times the
// other, and their work is counted, not timed: files parsed, files resolved again,
// files written anew into the read model, rows the next search indexes, bytes
// allocated. A step that starts to visit every file fails here before it shows as
// seconds on a large repository (docs/engine/performance.md, "What a save costs").
#include "../core/temp_dir.hpp"
#include "../perf/counted_alloc.hpp"
#include "../workspace/fake_watcher.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/symbol_diff.hpp"
#include "engine/index/workspace_index.hpp"
#include "index_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

constexpr int few = 40;
constexpr int many = 400;
constexpr int files_per_package = 4;

/// What one more file may add to the bytes a save allocates: its pointer in the
/// record list and its entries in the per-file columns, copied with each version.
/// Measured 29 to 125, 207 for a file removed and 241 for one added: each file that waits
/// for a name in its path (`src`, in every package) is asked whether an import moved, and whether
/// the directory that `./model` names has a package.json puts its path together.
/// Resolving a file again takes kilobytes. On Windows the debug library's containers take
/// more: 369 for a file added, when it was 196 here.
#if defined(_MSVC_STL_VERSION)
constexpr std::uint64_t bytes_per_file = 480;
#else
constexpr std::uint64_t bytes_per_file = 260;
#endif

/// The same for a command that takes in a change, beside what one that only answers takes: a
/// file's place in the resolver's tables, its path in four of them, and its part of what the
/// checkpoint writes anew. Measured 2253, and 2638 under AddressSanitizer. A file that is read
/// back is 4 KB and more.
/// MSVC's debug library gives every string, vector and map a block of its own for its iterators
/// (_Container_proxy, 16 bytes), and grows a buffer by half where others double it: 4142 then.
#if defined(_MSVC_STL_VERSION)
constexpr std::uint64_t started_bytes_per_file = 3840;
#else
constexpr std::uint64_t started_bytes_per_file = 2816;
#endif

std::string package(int i) {
    return "packages/p" + std::to_string(i);
}

/// A monorepo as they are: every package has a `src` with an `index.ts` and a `test`
/// that imports `../src/...`, and imports the package before it by name. Package 0 is
/// imported by packages 1 to 3 alone.
void write_workspace(const fs::path& root, int packages) {
    const auto spit = [&root](const std::string& path, const std::string& text) {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path, std::ios::binary) << text;
    };
    spit("package.json", R"({"name":"root","private":true,"workspaces":["packages/*"]})");
    for (int i = 0; i < packages; ++i) {
        const std::string n = std::to_string(i);
        const std::string of = std::to_string(i < 4 ? 0 : i - 1);
        spit(package(i) + "/package.json",
             R"({"name":"@app/p)" + n + R"(","main":"./src/index.ts"})");
        spit(package(i) + "/src/index.ts",
             "export * from './model';\nexport * from './service';\n");
        spit(package(i) + "/src/model.ts", "export interface Model" + n + " { id: string }\n" +
                                               "export function make" + n + "(): Model" + n +
                                               " { return { id: '" + n + "' }; }\n");
        spit(package(i) + "/src/service.ts",
             "import { make" + n + " } from './model';\n" +
                 (i == 0 ? "" : "import { run" + of + " } from '@app/p" + of + "';\n") +
                 "export function run" + n + "(): string {\n" +
                 (i == 0 ? "" : "  run" + of + "();\n") + "  return make" + n + "().id;\n}\n");
        spit(package(i) + "/test/service.test.ts",
             "import { run" + n + " } from '../src/service';\ntest('runs', () => { run" + n +
                 "(); });\n");
    }
}

struct Work {
    std::uint64_t parsed = 0;
    std::uint64_t resolved = 0;
    std::size_t republished = 0;
    /// Rows the search after it indexed.
    std::size_t searched = 0;
    /// Files a diff of the versions before and after finds.
    std::size_t differ = 0;
    std::uint64_t bytes = 0;
};

class Edited {
public:
    explicit Edited(int packages)
        : Edited([packages](const fs::path& root) { write_workspace(root, packages); }) {}

    explicit Edited(const std::function<void(const fs::path&)>& write) : pool_(2) {
        write(root());
        clock_.pass(std::chrono::hours{1}); // or a slow run reads them all once more in between
        indexer::IndexOptions o;
        o.registry = analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin());
        o.pool = &pool_;
        o.clock = &clock_;
        o.auto_base = false;
        o.watcher = [this](const fs::path&) { return fake_watcher(kernel_); };
        index_ = std::make_unique<indexer::WorkspaceIndex>(root(), std::move(o));
        index_->settle();
        index_->snapshot()->search();
    }

    Work after(const std::string& path, const std::string& text) {
        const auto folder = fs::path(path).parent_path();
        if (fs::create_directories(root() / folder)) {
            kernel_.subtree(folder.generic_string() + "/"); // nobody watches in there yet
        }
        std::ofstream(root() / path, std::ios::binary) << text;
        return integrate(path);
    }

    Work after_removing(const std::string& path) {
        fs::remove(root() / path);
        return integrate(path);
    }

private:
    fs::path root() const { return scratch_.path() / "repo"; }

    Work integrate(const std::string& path) {
        kernel_.path(path);
        const auto before = index_->snapshot();
        Work work;
        indexer::SettleReport report;
        work.bytes = perf::count_allocations([&] { report = index_->settle(); }).bytes;
        EXPECT_EQ(report.changed, 1U) << path;
        work.parsed = report.parsed;
        work.resolved = report.apply.files_resolved;
        work.republished = report.apply.files_republished;
        work.searched = report.snapshot->search().added_rows();
        work.differ = indexer::changed_files(*before, *report.snapshot).size();
        return work;
    }

    PassingClock clock_;
    TempDir scratch_;
    FakeKernel kernel_;
    core::BackgroundPool pool_;
    std::unique_ptr<indexer::WorkspaceIndex> index_;
};

/// The same edits, in the same order, whatever the workspace's size.
std::map<std::string, Work> work_in(int packages) {
    Edited repo(packages);
    std::map<std::string, Work> out;
    const std::string service = "import { make0 } from './model';\n"
                                "export function run0(): string {\n  return make0().id;\n}\n";
    out["body"] = repo.after("packages/p0/src/service.ts",
                             "import { make0 } from './model';\n"
                             "export function run0(): string {\n  return make0().id + '!';\n}\n");
    out["comment"] = repo.after("packages/p0/src/service.ts", "// why\n" + service);
    out["signature"] =
        repo.after("packages/p0/src/service.ts",
                   "import { make0 } from './model';\n"
                   "export function run0Renamed(): string {\n  return make0().id;\n}\n");
    out["signature back"] = repo.after("packages/p0/src/service.ts", service);
    out["file added"] =
        repo.after("packages/p0/src/extra.ts", "export function extra(): number { return 1; }\n");
    out["file removed"] = repo.after_removing("packages/p0/src/extra.ts");
    return out;
}

TEST(SaveGrowth, AnEditDoesTheSameWorkInAWorkspaceTenTimesTheSize) {
    const auto small = work_in(few);
    const auto large = work_in(many);
    constexpr std::uint64_t more_files = (many - few) * files_per_package;
    for (const auto& [edit, in_small] : small) {
        SCOPED_TRACE(edit);
        const Work& in_large = large.at(edit);
        std::printf("measured: %-15s parsed %llu, resolved %llu, republished %zu, searched %zu; "
                    "%llu B in %d files, %llu B in %d\n",
                    edit.c_str(), static_cast<unsigned long long>(in_large.parsed),
                    static_cast<unsigned long long>(in_large.resolved), in_large.republished,
                    in_large.searched, static_cast<unsigned long long>(in_small.bytes),
                    few * files_per_package, static_cast<unsigned long long>(in_large.bytes),
                    many * files_per_package);
        EXPECT_EQ(in_large.parsed, in_small.parsed);
        EXPECT_EQ(in_large.resolved, in_small.resolved);
        EXPECT_EQ(in_large.republished, in_small.republished);
        EXPECT_EQ(in_large.searched, in_small.searched);
        EXPECT_EQ(in_large.differ, 1U);
        EXPECT_LE(in_large.bytes, in_small.bytes + more_files * bytes_per_file);
    }
    EXPECT_LE(large.at("body").resolved, 1U) << "no other file sees a body";
    // Itself, its test, the barrel that re-exports it, and what imports that barrel.
    EXPECT_GE(large.at("signature").resolved, 4U);
    EXPECT_LE(large.at("signature").resolved, 12U);
    // Every test spells the `src` it is in, and none imports it.
    EXPECT_LE(large.at("file added").resolved, 1U);
    EXPECT_EQ(large.at("file removed").resolved, 0U);
}

constexpr int modules = 800;

struct Edit {
    std::string what;
    std::string path;
    std::string text;
    std::string back; // "": it goes again
};

std::string within(std::string text, const std::string& at, const std::string& more) {
    return text.insert(text.find(at), more);
}

/// Each of `edits`, and the way back, resolves the file and a few beside it, of `files`.
void news_to_none(Edited& repo, const std::vector<Edit>& edits, int files) {
    for (const auto& edit : edits) {
        SCOPED_TRACE(edit.what);
        const auto there = repo.after(edit.path, edit.text).resolved;
        const auto back =
            (edit.back.empty() ? repo.after_removing(edit.path) : repo.after(edit.path, edit.back))
                .resolved;
        std::printf("measured: %-36s %llu of %d resolved, %llu back\n", edit.what.c_str(),
                    static_cast<unsigned long long>(there), files,
                    static_cast<unsigned long long>(back));
        EXPECT_LE(there, 4U);
        EXPECT_LE(back, 4U);
    }
}

/// A Python project of a package `shop` that all of it is built on, as Django's `db.models` is: it
/// has its names by stars, its modules import each other, and `shop/util.py` is in none of these
/// circles. Each of the 800 modules uses all of that at its top, where Python may be half way
/// through a module, and imports the one before it.
void write_modules(const fs::path& root) {
    const auto spit = [&root](const std::string& path, const std::string& text) {
        fs::create_directories((root / path).parent_path());
        std::ofstream(root / path, std::ios::binary) << text;
    };
    spit("shop/__init__.py", "from .fields import *\nfrom .query import *\n"
                             "from .util import join\n");
    spit("app/__init__.py", "");
    for (int i = 0; i < modules; ++i) {
        const std::string n = std::to_string(i);
        const std::string before = std::to_string(i == 0 ? 1 : i - 1);
        const std::string imports = "import os\n\nimport shop\nfrom shop import join, util\n"
                                    "from . import m" +
                                    before + " as before\n\n";
        const std::string uses = "PATH = os.path.join(\"a\", join(\"b\"), util.join(\"c\"))\n\n\n";
        const std::string row = "class Row" + n +
                                "(shop.Field):\n    name = shop.CharField()\n"
                                "    rows = shop.Query()\n\n\n";
        const std::string run = "def run" + n + "():\n    return before.run" + before + "()\n";
        spit("app/m" + n + ".py", imports + uses + row + run);
    }
}

const std::string kFields = "from . import query\n\n\nclass Field:\n    pass\n\n\n"
                            "class CharField(Field):\n    def rows(self):\n"
                            "        from .query import Query\n\n        return Query()\n";
const std::string kQuery = "import os\n\nfrom .fields import Field\n\n\nclass Query:\n"
                           "    pass\n\n\ndef last():\n    from .fields import CharField\n\n"
                           "    return CharField()\n";
const std::string kUtil = "import os\n\n\ndef join(path):\n    return os.fspath(path)\n";

// An agent saves all day, and what it saves is in the middle of everything. Which files hear of an
// import, of one more function or of a new file is told by what they asked, not by its name.
TEST(SaveGrowth, AnEditOfAPythonModuleThatAllUseIsNewsToNone) {
    Edited repo([](const fs::path& root) {
        write_modules(root);
        std::ofstream(root / "shop/fields.py", std::ios::binary) << kFields;
        std::ofstream(root / "shop/query.py", std::ios::binary) << kQuery;
        std::ofstream(root / "shop/util.py", std::ios::binary) << kUtil;
    });

    const std::vector<Edit> edits{
        {"an import of a library", "shop/util.py", "import zlib\n" + kUtil, kUtil},
        {"one that all have", "shop/fields.py", "import os\n" + kFields, kFields},
        {"a constant", "shop/fields.py", within(kFields, "class CharField", "LIMIT = 3\n\n\n"),
         kFields},
        {"a function in the middle", "shop/query.py",
         within(kQuery, "def last", "def first():\n    return 1\n\n\n"), kQuery},
        {"a function at the end", "shop/query.py", kQuery + "\n\ndef end():\n    return 1\n",
         kQuery},
        {"a new file with a star of a library", "new_star.py", "from os.path import *\n", ""},
        {"a new file with an import", "app/new.py", "import os\n", ""},
        {"a new file that uses the hub", "app/new_use.py",
         "import shop\nfrom shop import join\n\n\nPATH = join(\"d\")\nROW = shop.CharField()\n",
         ""},
        {"a new package", "far/__init__.py", "import os\n", ""},
        {"a new list of names", "far/names.py", "__all__ = [\"join\"]\n", ""},
    };
    news_to_none(repo, edits, modules + 6);
    // `from . import late` is written before the file is, and every module has such an import.
    repo.after("app/waits.py", "from . import late\n");
    EXPECT_LE(repo.after("app/late.py", "LIMIT = 3\n").resolved, 4U);
    EXPECT_LE(repo.after_removing("app/late.py").resolved, 4U);
    // And what they do ask for reaches them.
    EXPECT_GE(repo.after("shop/fields.py", within(kFields, "class CharField", "Field = None\n\n\n"))
                  .resolved,
              static_cast<std::uint64_t>(modules));
}

const std::string kRepo = "import { Other, Row } from './row';\n\n"
                          "export class Repo {\n  row = new Row();\n  other = new Other();\n"
                          "  find(): Row {\n    return this.row;\n  }\n}\n\n"
                          "export const repo = new Repo();\n";

// What `repo.find()` gives rests on the class, on the constant and on the method of another file:
// on what those are, and on nothing else that is written there.
TEST(SaveGrowth, AnEditOfATypeScriptValueThatAllUseIsNewsToNone) {
    Edited repo([](const fs::path& root) {
        fs::create_directories(root / "db");
        fs::create_directories(root / "app");
        std::ofstream(root / "db/repo.ts", std::ios::binary) << kRepo;
        std::ofstream(root / "db/row.ts", std::ios::binary)
            << "export class Row { run(): void {} }\nexport class Other { run(): void {} }\n";
        for (int i = 0; i < modules; ++i) {
            const std::string n = std::to_string(i);
            const std::string before = std::to_string(i == 0 ? 1 : i - 1);
            std::ofstream(root / ("app/m" + n + ".ts"), std::ios::binary)
                << "import { repo } from '../db/repo';\nimport { run" + before + " } from './m" +
                       before + "';\n\nexport function run" + n +
                       "(): void {\n  repo.find().run();\n  run" + before + "();\n}\n";
        }
    });
    news_to_none(
        repo,
        {
            {"an import of a library", "db/repo.ts", "import zlib from 'zlib';\n" + kRepo, kRepo},
            {"a constant", "db/repo.ts", within(kRepo, "export class", "export const LIMIT = 3;\n"),
             kRepo},
            {"a function at the end", "db/repo.ts",
             kRepo + "\nexport function end(): number {\n  return 1;\n}\n", kRepo},
            {"a method before it", "db/repo.ts", within(kRepo, "  find()", "  shut(): void {}\n"),
             kRepo},
            {"its body", "db/repo.ts", within(kRepo, "    return this", "    this.shut?.();\n"),
             kRepo},
            {"a new file that uses it", "app/new_use.ts",
             "import { repo } from '../db/repo';\nrepo.find().run();\n", ""},
        },
        modules + 2);
    auto other = kRepo;
    other.replace(other.find("find(): Row"), 11, "find(): Other");
    EXPECT_GE(repo.after("db/repo.ts", other).resolved, static_cast<std::uint64_t>(modules));
}

/// What a command allocates that starts from a saved index: to answer, and to take in one
/// changed body and save that.
struct Command {
    std::uint64_t answer = 0;
    std::uint64_t change = 0;
};

Command command_in(int packages) {
    TempDir scratch;
    const auto root = scratch.path() / "repo";
    write_workspace(root, packages);
    PassingClock clock;
    clock.pass(std::chrono::hours{1}); // or a file just written is read again, or not, by the time
    core::BackgroundPool pool(2);
    const auto open = [&] {
        indexer::IndexOptions o;
        o.registry = analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin());
        o.pool = &pool;
        o.clock = &clock;
        o.cache_dir = scratch.path() / "cache";
        o.auto_base = false;
        return std::make_unique<indexer::WorkspaceIndex>(root, std::move(o));
    };
    const auto first = open();
    first->settle();
    EXPECT_TRUE(first->checkpoint().has_value());
    Command out;
    out.answer = perf::count_allocations([&] {
                     auto index = open();
                     index->reconcile();
                     index->load_answers();
                 }).bytes;
    std::ofstream(root / "packages/p0/src/service.ts", std::ios::binary)
        << "import { make0 } from './model';\n"
           "export function run0(): string {\n  return make0().id + '!';\n}\n";
    out.change = perf::count_allocations([&] {
                     auto index = open();
                     const auto report = index->settle();
                     EXPECT_LE(report.apply.files_resolved, 1U);
                     EXPECT_TRUE(index->checkpoint().has_value());
                 }).bytes;
    return out;
}

// Each command of a shell is a process of its own. One that reads every file back before it
// takes in a change costs 4 KB and more a file; this one has a file's place in each table.
TEST(SaveGrowth, ACommandThatTakesInOneChangeReadsNoOtherFile) {
    const auto small = command_in(few);
    const auto large = command_in(many);
    constexpr std::uint64_t more_files = (many - few) * files_per_package;
    const auto per_file = [&](std::uint64_t Command::*of) {
        return (large.*of - small.*of) / more_files;
    };
    std::printf("measured: an answer %llu B a file, a change %llu\n",
                static_cast<unsigned long long>(per_file(&Command::answer)),
                static_cast<unsigned long long>(per_file(&Command::change)));
    EXPECT_LE(per_file(&Command::change), per_file(&Command::answer) + started_bytes_per_file);
}

} // namespace
} // namespace ulsp::test
