// Interactive latency under background indexing (spec §6.4, plan 101 slice 15): while this
// repository is indexed from scratch on every core, a hover on an open document is answered from
// the open buffer and published snapshots, never waiting on the index.
//
// The spec's 30 ms p99 is a time on a machine with nothing else to do. Held to one here, the test
// failed whenever the machine was busy (p99 190 ms at a load of 30 on 8 cores, 6 ms a minute
// later). What makes a hover late by our own doing is counted instead, on the thread that answers
// it: how often it had to wait (waits.hpp), and what it computed itself. That it is never queued
// behind the index is lsp_starvation_test.cpp's.
#include "engine/core/thread_time.hpp"
#include "lsp_fixture.hpp"
#include "waits.hpp"

#include <algorithm>
#include <iostream>

namespace ulsp::test {
namespace {

using std::chrono::milliseconds;
using std::chrono::nanoseconds;

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool sanitized = true;
#elif defined(__has_feature)
constexpr bool sanitized = __has_feature(address_sanitizer) || __has_feature(thread_sanitizer);
#else
constexpr bool sanitized = false;
#endif

/// What answering cost the thread that did.
struct Answered {
    std::uint64_t waits = 0;
    nanoseconds cpu{};
};

/// When this thread began to answer the hover it is answering; other threads send messages too.
thread_local std::optional<Answered> t_begun;

class LspLatency : public LspFixture {};

TEST_F(LspLatency, AHoverWaitsForNothingWhileTheRepositoryIndexes) {
    index_threads_ = 0; // every core indexes
    // Both run on the thread that answers: as the handler begins, and as its response is sent.
    std::vector<Answered> answered; // by one thread at a time: a hover is asked after the other
    on_request_ = [&](std::string_view method, const std::stop_token& /*stop*/) {
        if (method == "textDocument/hover") {
            t_begun = Answered{thread_waits().value_or(0), core::thread_cpu_time()};
        }
    };
    log_.on_send_ = [&] {
        if (t_begun) {
            answered.push_back({thread_waits().value_or(0) - t_begun->waits,
                                core::thread_cpu_time() - t_begun->cpu});
            t_begun.reset();
        }
    };
    const fs::path root = fs::canonical(ULSP_REPO_ROOT);
    start(R"(["utf-16"])", {lsp::path_to_uri(root)});

    const fs::path file = root / "engine/src/lsp/server.cpp";
    const std::string text = slurp(file);
    const std::string doc = lsp::path_to_uri(file);
    open(doc, text, "cpp");
    // Hover the first call of build_capabilities: a definition in this file.
    const std::size_t at_byte = text.find("build_capabilities(out");
    ASSERT_NE(at_byte, std::string::npos);
    const auto line = static_cast<std::uint32_t>(
        std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at_byte), '\n'));
    const auto column = static_cast<std::uint32_t>(at_byte - (text.rfind('\n', at_byte) + 1) + 3);

    const auto state = [&] {
        return std::string(request("ulsp/status", "{}")
                               .result()
                               .require("folders")
                               .elements()
                               .at(0)
                               .require("state")
                               .as_string());
    };
    const bool indexing_before = state() == "loading";
    constexpr std::size_t samples = 300;
    for (std::size_t i = 0; i < samples; ++i) {
        const Reply r = request("textDocument/hover", at(doc, line, column));
        ASSERT_EQ(r.error(), 0) << r.message();
        ASSERT_FALSE(r.result().is_null()) << "hover found nothing at " << line << ":" << column;
    }
    EXPECT_TRUE(indexing_before) << "the index finished before the first hover: nothing measured";
    ASSERT_EQ(answered.size(), samples);
    const auto waited =
        std::ranges::count_if(answered, [](const Answered& a) { return a.waits > 0; });
    std::ranges::sort(answered, {}, &Answered::cpu);
    const auto p99 =
        std::chrono::duration<double, std::milli>(answered[samples * 99 / 100 - 1].cpu);
    std::cout << waited << " of " << samples << " hovers waited; p99 of what each computed "
              << p99.count() << " ms\n";
    // One in a hundred: the first compiles its language's queries, and a page of the program may
    // have to be read. A sanitizer's runtime has locks of its own.
    if (!sanitized) {
        EXPECT_LE(waited, 3) << "a hover waits on something the index holds";
    }
    // 0.3 ms in a debug build: a hover that reads the document again for itself is over this.
    EXPECT_LE(p99, milliseconds{sanitized ? 300 : 30});
}

} // namespace
} // namespace ulsp::test
