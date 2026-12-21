// The interactive pool is never starved by background indexing (spec §6.4,
// plan 101 slice 15), proved by synchronisation rather than by a clock: every
// background index worker is held inside a file's extraction, and hover on an
// open document is still answered, again and again, while not one of those
// files is let go. A hover that queued behind the index, or waited on it,
// would never be answered (the fixture's wait gives up and fails the test).
//
// lsp_latency_test.cpp keeps the spec's wall-clock p99 on the real repository;
// a clock under load says little, this does not depend on one.
#include "lsp_fixture.hpp"

#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>

namespace ulsp::test {
namespace {

/// Where the extraction jobs wait until the test lets them go.
class Gate {
public:
    /// From a job: counted, then held until `open()`.
    void enter() {
        std::unique_lock lock(mutex_);
        ++held_;
        changed_.notify_all();
        changed_.wait(lock, [this] { return open_; });
    }

    void open() {
        {
            const std::scoped_lock lock(mutex_);
            open_ = true;
        }
        changed_.notify_all();
    }

    /// Whether `jobs` are held at once, within the fixture's wait limit.
    bool holds(std::size_t jobs) {
        std::unique_lock lock(mutex_);
        return changed_.wait_for(lock, wait_limit, [&] { return held_ >= jobs; });
    }

    std::size_t held() {
        const std::scoped_lock lock(mutex_);
        return held_;
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    std::size_t held_ = 0;
    bool open_ = false;
};

/// Opens the gate on the way out, whatever failed: the server joins its workers after.
class Opener {
public:
    explicit Opener(std::shared_ptr<Gate> gate) : gate_(std::move(gate)) {}

    ~Opener() { gate_->open(); }

    Opener(const Opener&) = delete;
    Opener& operator=(const Opener&) = delete;
    Opener(Opener&&) = delete;
    Opener& operator=(Opener&&) = delete;

private:
    std::shared_ptr<Gate> gate_;
};

class LspStarvation : public LspFixture {};

TEST_F(LspStarvation, HoverIsAnsweredWhileEveryIndexWorkerIsHeld) {
    // Shared with the jobs, which may outlive the test body; leaving it opens the gate.
    const auto gate = std::make_shared<Gate>();
    const Opener opener(gate);
    extract_fault_ = [gate](const std::string&) { gate->enter(); };
    start();
    const auto doc = uri("src/config.ts");
    open(doc, slurp(repo() / "src/config.ts"), "typescript");
    ASSERT_TRUE(gate->holds(index_threads_)) << "the index never held every worker";

    constexpr int kHovers = 50;
    for (int i = 0; i < kHovers; ++i) {
        const Reply r = request("textDocument/hover", at(doc, 1, 17)); // parseConfig
        ASSERT_EQ(r.error(), 0) << r.message();
        ASSERT_FALSE(r.result().is_null()) << "hover " << i << " found nothing";
        EXPECT_NE(std::string(r.result().require("contents").require("value").as_string())
                      .find("function parseConfig(path: string): Config"),
                  std::string::npos);
    }
    EXPECT_EQ(gate->held(), index_threads_) << "a held job was let go: the index moved on";
}

} // namespace
} // namespace ulsp::test
