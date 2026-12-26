// Which files a question takes first of a repository that is not indexed yet (ADR 0015): the
// ones that define what it names, before the many that only use it.
#include "../core/temp_dir.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/session/demand.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using namespace ulsp;
using session::PathSet;

class EngineDemand : public testing::Test {
protected:
    EngineDemand() { limits_.max_files = 1; }

    void write(const std::string& path, const std::string& text) {
        test::write_file(dir_.path() / path, text);
        live_.insert(path);
    }

    PathSet seed(const std::string& query) {
        return session::select_seed(std::vector<std::string>(live_.begin(), live_.end()),
                                    dir_.path(), {{}, query}, limits_,
                                    analysis::parse::LanguageRegistry::builtin(), pool_, {});
    }

    test::TempDir dir_;
    PathSet live_;
    session::DemandLimits limits_;
    core::BackgroundPool pool_{2};
};

struct Spelling {
    std::string extension;
    /// Lines that define `Thing`, and lines that only use it.
    std::vector<std::string> definitions;
    std::vector<std::string> uses;
};

TEST_F(EngineDemand, TheFileThatDefinesANameComesBeforeThoseThatUseIt) {
    const std::vector<Spelling> spellings{
        {".c",
         {"struct Thing {", "#define Thing(x) x", "static inline int Thing(int a, char *b) {"},
         {"struct Thing *at;", "int a = Thing(1);", "f(struct Thing *t);", "// the Thing is"}},
        {".cpp",
         {"class Thing final : public Base {", "enum class Thing {",
          "template <class T> class Thing {"},
         {"class Thing;", "const Thing& at,", "Thing at;", "return Thing(a);"}},
        {".cs",
         {"public sealed class Thing : Base", "public async Task<int> Thing(int a) {"},
         {"var x = new Thing();", "using Thing = X;", "Thing Make() => null;"}},
        {".dart", {"class Thing extends Base {"}, {"final x = Thing();", "return Thing();"}},
        {".ex", {"defmodule App.Thing do"}, {"alias App.Thing", "%Thing{}", "Thing.run(1)"}},
        {".go",
         {"type Thing struct {", "func (r *Row) Thing(a int) (int, error) {"},
         {"x := Thing{}", "func f(t Thing) {", "return r.Thing()", "var x Thing"}},
        {".java",
         {"public final class Thing<T> {", "public static <T> List<T> Thing(int a) {"},
         {"import app.Thing;", "Thing t = new Thing();", "class Other extends Thing {"}},
        {".js",
         {"export default class Thing {", "async function Thing(a) {", "const Thing = () => {"},
         {"import { Thing } from './x'", "const { Thing } = x", "new Thing()", "return Thing"}},
        {".kt",
         {"data class Thing(val x: Int)", "override suspend fun Thing(a: Int): Int {"},
         {"import app.Thing", "val t = Thing()", "fun f(t: Thing) = 1"}},
        {".py",
         {"class Thing(Base):", "    async def Thing(self):", "Thing = 1"},
         {"from x import Thing", "Thing()", "return Thing", "    Thing = 1", "raise Thing(1)"}},
        {".rb",
         {"class App::Thing < Base", "  def self.Thing(a)", "module Thing"},
         {"include Thing", "Thing.new", "class Other < Thing", "raise Thing, 'x'"}},
        {".rs",
         {"pub(crate) struct Thing {", "pub async fn Thing<T>(a: T) -> Result<(), Error> {"},
         {"use app::Thing;", "impl Base for Thing {", "Thing::new()", "impl Thing {"}},
        {".scala", {"final case class Thing(a: Int) extends Base {"}, {"import app.Thing"}},
        {".swift",
         {"public final class Thing: Base {", "static func Thing(a: Int) async throws -> Int {"},
         {"let t = Thing()", "func f(t: Thing) {"}},
        {".ts",
         {"export interface Thing {", "export async function Thing<T>(a: T): Promise<T> {"},
         {"import { type Thing } from './x'", "  type Thing,", "f(x as Thing)", "return Thing(1)"}},
        {".zig", {"pub fn Thing(a: u32) void {"}, {"return Thing(1);"}},
    };
    for (const auto& [extension, definitions, uses] : spellings) {
        for (const std::string& definition : definitions) {
            live_.clear();
            const std::string deep = "far/below/all/of/the/others" + extension;
            std::string text;
            for (const std::string& use : uses) {
                text += use + "\n";
            }
            write(deep, text + definition + "\n");
            for (std::size_t i = 0; i < uses.size(); ++i) {
                write(std::to_string(i) + extension, "\n" + uses[i] + "\n");
            }
            EXPECT_EQ(seed("Thing"), PathSet{deep}) << definition;
        }
    }
}

TEST_F(EngineDemand, AWordOfItsOwnComesBeforeAPartOfALongerOne) {
    write("a.py", "RowSets = MyRowSet\n");
    write("some/where/deeper.py", "print(RowSet)\n");
    write("b.py", "nothing\n");
    EXPECT_EQ(seed("RowSet"), PathSet{"some/where/deeper.py"});
    limits_.max_files = 9;
    EXPECT_EQ(seed("RowSet"), (PathSet{"a.py", "some/where/deeper.py"}));
}

TEST_F(EngineDemand, AFileCalledLikeTheWordComesBeforeThoseThatOnlyHaveIt) {
    write("a.py", "print(rowset)\n");
    write("some/where/rowset.py", "print(rowset)\n");
    EXPECT_EQ(seed("rowset"), PathSet{"some/where/rowset.py"});
}

// `the` is in every file, and its lines are not parsed at the expense of the name's.
TEST_F(EngineDemand, TheRarestWordIsLookedAtFirst) {
    for (int i = 0; i < 30; ++i) {
        write("t" + std::to_string(i) + ".py", "import the\nimport the\n");
    }
    write("u.py", "import RowSet\n");
    write("some/where/deeper.py", "class RowSet:\n    pass\n");
    limits_.max_judged_lines = 2;
    EXPECT_EQ(seed("the RowSet"), PathSet{"some/where/deeper.py"});
    limits_.max_judged_lines = 0;
    EXPECT_EQ(seed("the RowSet"), PathSet{"u.py"}) << "the limit holds";
}

// Texts for which a look around each word without a limit would take longer than a test may.
TEST_F(EngineDemand, AFileMadeOfOneNameIsNotReadAgainForEachOfThem) {
    std::string chain;
    std::string open;
    std::string lines;
    while (chain.size() < 1'000'000) {
        chain += "Thing.";
        open += ") Thing ";
        lines += "a Thing (\n";
    }
    write("chain.py", chain);
    write("open.go", open);
    write("lines.ts", lines);
    EXPECT_EQ(seed("Thing").size(), 1U);
}

} // namespace
