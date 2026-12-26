// What one file may cost the pool it is extracted on.
#include "../core/temp_dir.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/core/error.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/extract_job.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

/// The one outcome of extracting `text` as deep.cpp within 100 ms of processor time.
indexer::ExtractOutcome extracted_in_time(const std::string& text,
                                          const indexer::ExtractFault& fault = {}) {
    const TempDir repo;
    repo.write("deep.cpp", text);
    core::BackgroundPool pool(1);
    indexer::ExtractCounters counters;
    std::vector<indexer::ExtractRequest> requests(1);
    requests[0].path = "deep.cpp";
    requests[0].max_time = std::chrono::milliseconds{100};
    const auto nothing_cached = [](const analysis::extract::FactsKey&) {
        return std::shared_ptr<const indexer::Extracted>{};
    };
    return indexer::run_extract_jobs(repo.path(), requests,
                                     analysis::parse::LanguageRegistry::builtin(), nothing_cached,
                                     pool, counters, nullptr, fault)
        .at(0);
}

void expect_too_slow(const indexer::ExtractOutcome& out) {
    ASSERT_EQ(out.kind, indexer::ExtractOutcome::Kind::source);
    const std::string& failure = out.record->extracted->failure;
    EXPECT_NE(failure.find("100 ms of processor time"), std::string::npos) << failure;
}

// tree-sitter does not finish this text in a minute. The worker is back, and the
// file is one that failed: on record, not asked for again until it changes.
TEST(EngineExtractLimits, AFileThatTakesTooLongIsAFailedFile) {
    std::string text;
    for (int i = 0; i < 20'000; ++i) {
        text += "def f():\n ";
    }
    expect_too_slow(extracted_in_time(text));
}

// Where a stop is thrown and not returned: left pending, the file would be tried for ever.
TEST(EngineExtractLimits, OneThatIsStoppedByAnExceptionIsAFailedFileToo) {
    expect_too_slow(extracted_in_time("int a;\n", [](const std::string&) {
        while (!analysis::parse::TimeLimit::reached()) {
        }
        throw core::Cancelled("parse::parse", "stop requested during parse", "none");
    }));
}

// TypeScript's checker is 1.5 MiB, a test suite of VS Code 2.5: written by people, and asked about.
// Several of them take turns on a pool that has a thread for each.
TEST(EngineExtractLimits, LargeFilesAreParsedInTurn) {
    const TempDir repo;
    std::string text;
    while (text.size() < (std::size_t{3} << 19)) {
        text += "// what a line of a long file says, and nothing else\n";
    }
    std::vector<indexer::ExtractRequest> requests(4);
    for (std::size_t i = 0; i < requests.size(); ++i) {
        requests[i].path = "large" + std::to_string(i) + ".go";
        repo.write(requests[i].path, "package large\n" + text + "func last() {}\n");
    }
    core::BackgroundPool pool(4);
    indexer::ExtractCounters counters;
    const auto nothing_cached = [](const analysis::extract::FactsKey&) {
        return std::shared_ptr<const indexer::Extracted>{};
    };
    for (const auto& out : indexer::run_extract_jobs(repo.path(), requests,
                                                     analysis::parse::LanguageRegistry::builtin(),
                                                     nothing_cached, pool, counters, nullptr)) {
        ASSERT_EQ(out.kind, indexer::ExtractOutcome::Kind::source);
        EXPECT_FALSE(out.record->extracted->facts().unparsed);
        EXPECT_EQ(out.record->extracted->facts().defs.size(), 1U);
    }
}

} // namespace
} // namespace ulsp::test
