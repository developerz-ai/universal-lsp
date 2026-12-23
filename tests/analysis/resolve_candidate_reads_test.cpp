// What a lookup asks of a candidate's file. A name many files define is compared with each
// of them, for each reference to it: one more look into a candidate's file is one more
// for all of those, and on a large repository each is a cache miss. The counters of
// candidates do not see it (a rename of an export got a tenth dearer that way).
#include "project.hpp"

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <utility>

namespace {

using namespace ulsp::analysis;

/// Counts how often the resolver looks into a file.
class Counted final : public resolve::FactsSource {
public:
    Counted(extract::FileFacts facts, std::size_t& reads)
        : facts_(std::make_shared<const extract::FileFacts>(std::move(facts))), reads_(reads) {}

    const extract::FileFacts& surface() const override {
        ++reads_;
        return *facts_;
    }

    std::shared_ptr<const extract::FileFacts> full() const override { return facts_; }

private:
    std::shared_ptr<const extract::FileFacts> facts_;
    std::size_t& reads_;
};

constexpr int kFiles = 6; // each with a class that has every method called

/// Looks into the files of the candidates while a file with `calls` calls resolves.
std::size_t reads_for(int calls) {
    std::size_t reads = 0;
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    std::string methods;
    std::string uses;
    for (int m = 0; m < calls; ++m) {
        methods += " run" + std::to_string(m) + "() {}";
        uses += " x.run" + std::to_string(m) + "();";
    }
    for (int f = 0; f < kFiles; ++f) {
        const auto name = std::to_string(f);
        g.upsert("c" + name + ".ts",
                 std::make_shared<const Counted>(
                     test::extract("typescript", "export class C" + name + " {" + methods + " }\n"),
                     reads));
    }
    g.settle();
    test::feed(g, "use.ts", "export function go(x) {" + uses + " }\n");
    reads = 0;
    g.settle();
    return reads;
}

TEST(CandidateReads, ACandidatesFileIsLookedIntoOnceForAReference) {
    constexpr int kMore = 10;
    const auto more = reads_for(1 + kMore) - reads_for(1);
    EXPECT_EQ(more, static_cast<std::size_t>(kMore * kFiles));
}

} // namespace
