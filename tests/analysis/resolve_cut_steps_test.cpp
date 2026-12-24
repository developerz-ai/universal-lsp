// The time of a file may run out in the middle of any lookup. It is cut short there, with no
// edge it would not have had, and what the lookup had half made is left to no other file: theirs
// are the edges they always have. The time is made to run out from inside, at a chosen step
// (steps.hpp).
#include "analysis/parse/time_limit.hpp"
#include "analysis/resolve/resolver.hpp"
#include "engine/core/error.hpp"
#include "steps.hpp"
#include "support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using namespace std::chrono_literals;

using Files = std::map<std::string, std::string>;
using Facts = std::map<std::string, std::shared_ptr<const extract::FileFacts>>;
using Edges = std::vector<resolve::ResolvedEdge>;

constexpr std::chrono::milliseconds kLimit = 150ms; // far above what these files take

struct Resolved {
    std::vector<Edges> edges; // by file
    std::vector<resolve::FileId> cut;
    std::uint64_t steps = 0;
    std::uint64_t first = 0; // of them, until the first file was done
};

/// Works on until the time of the file being resolved is out; returns at once between files.
void spend() {
    try {
        const parse::TimeLimit none(0ms); // one a thread
        return;
    } catch (const ulsp::core::InvariantError&) {
        while (!parse::TimeLimit::reached()) {
        }
    }
}

/// `files` resolved; the time of the file at step `out_at` runs out there.
Resolved resolved(const Facts& files, std::uint64_t out_at = 0) {
    resolve::Resolver resolver{parse::LanguageRegistry::builtin()};
    for (const auto& [path, facts] : files) {
        (void)resolver.upsert(path, resolve::in_memory(facts));
    }
    Resolved out;
    out.edges.resize(files.size());
    const auto run = [&] {
        const auto begun = ulsp::test::steps();
        resolver.resolve(
            [&](resolve::FileId file, std::span<const resolve::ResolvedEdge> edges) {
                out.first = out.first == 0 ? ulsp::test::steps() - begun : out.first;
                out.edges.at(file).assign(edges.begin(), edges.end());
            },
            kLimit);
    };
    if (out_at == 0) {
        out.steps = ulsp::test::steps_of(run);
    } else {
        const ulsp::test::AtStep at(out_at, spend);
        run();
    }
    out.cut.assign(resolver.cut_short().begin(), resolver.cut_short().end());
    return out;
}

Facts facts_of(const std::string& language, const Files& texts) {
    Facts files;
    for (const auto& [path, text] : texts) {
        files[path] = std::make_shared<const extract::FileFacts>(test::extract(language, text));
    }
    return files;
}

void cut_anywhere(const std::string& language, const Files& texts) {
    const auto files = facts_of(language, texts);
    (void)resolved(files); // makes what is made once
    const auto whole = resolved(files);
    ASSERT_TRUE(whole.cut.empty());
    // Half of the places are in the first file: what all of them share is made there.
    constexpr int kPlaces = 24;
    int cuts = 0;
    for (int i = 0; i < kPlaces; ++i) {
        const auto of = i < kPlaces / 2 ? 2 * whole.first : whole.steps;
        const auto at = 1 + of * static_cast<std::uint64_t>(i) / kPlaces;
        const auto cut = resolved(files, at);
        cuts += cut.cut.empty() ? 0 : 1;
        for (resolve::FileId file = 0; file < files.size(); ++file) {
            SCOPED_TRACE("file " + std::to_string(file) + ", cut at step " + std::to_string(at));
            if (std::ranges::find(cut.cut, file) == cut.cut.end()) {
                EXPECT_TRUE(cut.edges[file] == whole.edges[file]);
                continue;
            }
            EXPECT_TRUE(std::ranges::all_of(cut.edges[file], [&](const auto& edge) {
                return std::ranges::find(whole.edges[file], edge) != whole.edges[file].end();
            }));
        }
    }
    EXPECT_GE(cuts, kPlaces / 4); // the rest ran out between two files, where no limit is
}

// What `Near` is made of is looked up from the header it stands in, by all that shows there:
// read once, for the first file that asks and for all after it.
TEST(ResolveCut, CppFilesOfOneHeader) {
    std::string header = "#pragma once\n";
    for (int i = 0; i < 120; ++i) { // most of what is read for the header
        header += "namespace n" + std::to_string(i) + " { using namespace std; }\n";
    }
    header += "namespace far { void hit(); struct Box { int size; void put(); }; }\n"
              "namespace mid { using namespace far; }\n"
              "namespace near { using namespace mid; struct Near : Box {}; }\n"
              "namespace same = near;\n"
              "struct Base { int kept; int get(); };\n"
              "struct Left : Base {};\n"
              "struct Right : far::Box, Left { struct In : Left { int own; }; };\n"
              "#define CALL(x) hit(x)\n";
    const std::string use =
        "#include \"all.hpp\"\nusing namespace near;\n"
        "void first(Near& x) { x.put(); }\n"
        "struct D : Right { int f() { put(); CALL(1); return kept + size; } };\n"
        "void run(Right& r, D& d) { hit(); same::hit(); r.get(); d.f(); }\n";
    cut_anywhere("cpp", {{"all.hpp", header}, {"a.cpp", use}, {"b.cpp", use}});
}

// A file whose own `#include`s were not all read may include anything: who includes it is sure
// of nothing it would have to rule out.
TEST(ResolveCut, AHeaderWhoseIncludesAreNotRead) {
    std::string header = "#pragma once\n";
    for (int i = 0; i < 1000; ++i) { // far more than are read between two looks at the time
        header += "#include \"other.hpp\"\n";
    }
    header += "#include \"leaf.hpp\"\n";
    const std::string main = "#include \"all.hpp\"\nvoid f(int) {}\nvoid run() { f(1); }\n";
    const auto files = facts_of("cpp", {{"all.hpp", header},
                                        {"leaf.hpp", "#pragma once\nvoid f(int, int = 0);\n"},
                                        {"main.cpp", main},
                                        {"other.hpp", "#pragma once\n"}});
    const auto certain = [](const Resolved& all) {
        return std::ranges::count(all.edges.at(2), graph::EdgeKind::calls,
                                  &resolve::ResolvedEdge::kind);
    };
    (void)resolved(files); // makes what is made once
    const auto whole = resolved(files);
    ASSERT_EQ(certain(whole), 0) << "either `f` may be meant";
    Resolved cut;
    for (std::uint64_t at = 500; cut.cut.empty() && at < whole.first; at += 500) {
        cut = resolved(files, at); // the first place a limit holds is in what comes first
    }
    ASSERT_EQ(cut.cut, std::vector<resolve::FileId>{0}) << "not in the middle of its includes";
    EXPECT_EQ(certain(cut), 0);
}

// Where the files of moved modules are is worked out for the crate at once, by the first file
// that asks, src/a.rs. That src/deep/sub.rs is one of them is the last thing read.
TEST(ResolveCut, RustFilesOfOneCrate) {
    std::string moved;
    for (int i = 0; i < 2000; ++i) { // most of the work there is
        moved += "pub fn f" + std::to_string(i) + "() {}\n";
    }
    cut_anywhere("rust", {{"src/lib.rs", "#[path = \"deep/other.rs\"]\nmod moved;\nmod a;\n"},
                          {"src/a.rs", "fn run() { crate::moved::f1(); }\n"},
                          {"src/deep/other.rs", moved + "fn own() {}\nmod sub;\n"},
                          {"src/deep/sub.rs", "fn run() { super::own(); }\n"}});
}

} // namespace
