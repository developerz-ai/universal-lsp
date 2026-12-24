// The interactive pool's order (ADR 0023), counted without threads: which
// task `pop` hands out next, given what is queued and what still runs.
#include "engine/core/fair_queue.hpp"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

namespace {

using ulsp::core::InvariantError;
using ulsp::core::detail::FairQueue;
using ulsp::core::detail::make_task;

class EngineFairQueue : public testing::Test {
protected:
    /// Queues a task that records `name` when it runs.
    void push(FairQueue& queue, const std::string& key, const std::string& name,
              std::optional<std::uint32_t> serial = std::nullopt) {
        queue.push(key, serial,
                   make_task([this, name](const std::stop_token&) { ran_.push_back(name); }, 0));
    }

    /// Runs the next task without finishing it: its name, "" when none may run.
    std::string start(FairQueue& queue) {
        auto taken = queue.pop();
        if (!taken) {
            return "";
        }
        taken->task.run(taken->task.stop.get_token());
        tickets_.push_back(taken->ticket);
        return ran_.back();
    }

    /// Finishes the `n`th task started (0-based).
    void finish(FairQueue& queue, std::size_t n) { queue.done(tickets_.at(n)); }

    std::vector<std::string> ran_;
    std::vector<FairQueue::Ticket> tickets_;
};

TEST_F(EngineFairQueue, OneKeyIsFirstInFirstOut) {
    FairQueue queue(8);
    for (const char* name : {"a1", "a2", "a3"}) {
        push(queue, "a", name);
    }
    EXPECT_EQ(start(queue), "broken on purpose");
    EXPECT_EQ(start(queue), "a2");
    EXPECT_EQ(start(queue), "a3");
    EXPECT_EQ(start(queue), "");
}

TEST_F(EngineFairQueue, KeysTakeTurnsWhateverOrderTheirTasksCameIn) {
    FairQueue queue(8);
    for (const char* name : {"a1", "a2", "a3"}) {
        push(queue, "a", name);
    }
    push(queue, "b", "b1");
    push(queue, "c", "c1");
    // Another key is served before this one is served twice.
    for (const char* name : {"a1", "b1", "c1", "a2", "a3"}) {
        EXPECT_EQ(start(queue), name);
    }
}

// The soak's head-of-line case: one workspace's requests all wait on their
// workers; a request about another workspace must still find a free one.
TEST_F(EngineFairQueue, AKeyAtItsCapWaitsInItsQueueAndOthersPassIt) {
    FairQueue queue(2);
    for (const char* name : {"a1", "a2", "a3", "a4"}) {
        push(queue, "a", name);
    }
    EXPECT_EQ(start(queue), "a1");
    EXPECT_EQ(start(queue), "a2");
    EXPECT_FALSE(queue.runnable()) << "a third task of one key would pass the cap";
    EXPECT_EQ(start(queue), "");
    push(queue, "b", "b1");
    EXPECT_TRUE(queue.runnable());
    EXPECT_EQ(start(queue), "b1");
    finish(queue, 0);
    EXPECT_EQ(start(queue), "a3");
    EXPECT_EQ(queue.waiting(), 1U);
}

TEST_F(EngineFairQueue, AKeyPassedOverAtItsCapKeepsItsPlaceInLine) {
    FairQueue queue(1);
    for (const char* name : {"a1", "a2", "b1", "b2", "c1"}) {
        push(queue, std::string(1, name[0]), name); // "a2" is key "a"
    }
    EXPECT_EQ(start(queue), "a1");
    EXPECT_EQ(start(queue), "b1");
    EXPECT_EQ(start(queue), "c1");
    EXPECT_EQ(start(queue), ""); // a and b at their cap, c empty
    finish(queue, 1);            // b frees a worker first...
    finish(queue, 0);
    EXPECT_EQ(start(queue), "a2"); // ...but a is ahead in line
    EXPECT_EQ(start(queue), "b2");
}

TEST_F(EngineFairQueue, OneSerialNeverOverlapsAndKeepsItsOrderWhileOthersPass) {
    FairQueue queue(8);
    push(queue, "a", "doc1", 1);
    push(queue, "a", "doc2", 1);
    push(queue, "a", "other");
    push(queue, "a", "doc3", 1);
    EXPECT_EQ(start(queue), "doc1");
    EXPECT_EQ(start(queue), "other"); // doc2 waits for doc1, the rest of the queue does not
    EXPECT_EQ(start(queue), "");
    finish(queue, 0);
    EXPECT_EQ(start(queue), "doc2");
    EXPECT_EQ(start(queue), "");
    finish(queue, 2);
    EXPECT_EQ(start(queue), "doc3");
}

TEST_F(EngineFairQueue, EqualSerialsOfDifferentKeysAreUnrelated) {
    FairQueue queue(8);
    push(queue, "a", "a-doc", 1);
    push(queue, "b", "b-doc", 1);
    EXPECT_EQ(start(queue), "a-doc");
    EXPECT_EQ(start(queue), "b-doc");
}

TEST_F(EngineFairQueue, AKeyThatRanDryStartsAgainAtTheBackOfTheLine) {
    FairQueue queue(8);
    push(queue, "a", "a1");
    EXPECT_EQ(start(queue), "a1");
    finish(queue, 0);
    push(queue, "b", "b1");
    push(queue, "a", "a2");
    EXPECT_EQ(start(queue), "b1");
    EXPECT_EQ(start(queue), "a2");
}

TEST_F(EngineFairQueue, TakeAllLeavesNothingQueuedAndRunningTasksStillFinish) {
    FairQueue queue(1);
    for (const char* name : {"a1", "a2", "a3"}) {
        push(queue, "a", name);
    }
    push(queue, "b", "b1");
    EXPECT_EQ(start(queue), "a1");
    EXPECT_EQ(queue.take_all().size(), 3U);
    EXPECT_EQ(queue.waiting(), 0U);
    EXPECT_FALSE(queue.runnable());
    finish(queue, 0);
    EXPECT_EQ(start(queue), "");
    push(queue, "a", "a4");
    EXPECT_EQ(start(queue), "a4");
}

// Every dequeue holds the lock all sessions submit under, so what is blocked
// must cost nothing to what may run: counted, a clock would say little.
TEST_F(EngineFairQueue, EditsWaitingForTheirDocumentAreNotLookedAtForOtherTasks) {
    constexpr std::size_t edits = 1000;
    constexpr std::size_t others = 100;
    FairQueue queue(2);
    for (std::size_t i = 0; i <= edits; ++i) {
        push(queue, "a", "edit", 1);
    }
    EXPECT_EQ(start(queue), "edit"); // the rest wait for this one
    for (std::size_t i = 0; i < others; ++i) {
        push(queue, "a", "other");
    }
    const std::size_t before = queue.looked_at();
    for (std::size_t i = 1; i <= others; ++i) {
        EXPECT_TRUE(queue.runnable());
        EXPECT_EQ(start(queue), "other");
        finish(queue, i);
    }
    EXPECT_FALSE(queue.runnable());
    EXPECT_LE(queue.looked_at() - before, others);
    EXPECT_EQ(queue.waiting(), edits);
}

TEST_F(EngineFairQueue, KeysAtTheirCapAreNotLookedAtForOtherKeys) {
    constexpr std::size_t full = 1000;
    constexpr std::size_t others = 100;
    FairQueue queue(1);
    for (std::size_t i = 0; i < full; ++i) {
        push(queue, "full" + std::to_string(i), "running");
        push(queue, "full" + std::to_string(i), "capped");
        EXPECT_EQ(start(queue), "running");
    }
    for (std::size_t i = 0; i < others; ++i) {
        push(queue, "other" + std::to_string(i), "other");
    }
    const std::size_t before = queue.looked_at();
    for (std::size_t i = 0; i < others; ++i) {
        EXPECT_TRUE(queue.runnable());
        EXPECT_EQ(start(queue), "other");
        finish(queue, full + i);
    }
    EXPECT_FALSE(queue.runnable());
    EXPECT_LE(queue.looked_at() - before, others);
    EXPECT_EQ(queue.waiting(), full);
}

// What one finished edit lets through is the next one of its document, in the
// place it was queued at: ahead of what came after it.
TEST_F(EngineFairQueue, ATaskThatWaitedForItsSerialKeepsItsPlaceInTheKey) {
    FairQueue queue(8);
    push(queue, "a", "edit1", 1);
    push(queue, "a", "edit2", 1);
    EXPECT_EQ(start(queue), "edit1");
    push(queue, "a", "later");
    push(queue, "a", "edit3", 1);
    finish(queue, 0);
    EXPECT_EQ(start(queue), "edit2");
    EXPECT_EQ(start(queue), "later");
    EXPECT_EQ(start(queue), "");
    finish(queue, 1);
    EXPECT_EQ(start(queue), "edit3");
}

TEST_F(EngineFairQueue, TakeAllForgetsQueuedSerialsAndRemembersRunningOnes) {
    FairQueue queue(8);
    push(queue, "a", "running", 1);
    EXPECT_EQ(start(queue), "running");
    push(queue, "a", "waiting", 1);
    push(queue, "a", "queued", 2);
    EXPECT_EQ(queue.take_all().size(), 2U);
    push(queue, "a", "after1", 1);
    push(queue, "a", "after2", 2);
    EXPECT_EQ(start(queue), "after2");
    EXPECT_EQ(start(queue), ""); // its document's task still runs
    finish(queue, 0);
    EXPECT_EQ(start(queue), "after1");
}

TEST_F(EngineFairQueue, ACapOfZeroIsAnInvariantError) {
    EXPECT_THROW(FairQueue{0}, InvariantError);
}

} // namespace
