// Random operation sequences against a plain model (op_sequence.hpp): fixed
// seeds, so a failure names the one to run again. Alone, and with threads that
// read the sequence's snapshots while it goes on, each held to what the model
// answered when the snapshot was taken. Run it under ThreadSanitizer too.
#include "graph-lite.h"

#include "op_sequence.hpp"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using namespace graph_lite_test;

std::vector<uint8_t> random_bytes(uint64_t seed, size_t count) {
    std::mt19937_64 rng(seed);
    std::vector<uint8_t> bytes(count);
    for (uint8_t& byte : bytes)
        byte = static_cast<uint8_t>(rng());
    return bytes;
}

// A shard's seeds: each test stays inside the time one may take.
class GraphLiteOpSequences : public ::testing::TestWithParam<uint64_t> {};

TEST_P(GraphLiteOpSequences, ShortOnesAnswerAsTheModelDoesAfterEveryCall) {
    const TempFile file("sequence.bin");
    for (uint64_t seed = GetParam(); seed <= 64; seed += 4) {
        SCOPED_TRACE("seed " + std::to_string(seed));
        const std::vector<uint8_t> bytes = random_bytes(seed, 1200);
        try {
            const bool saves = kReplacesFiles && GetParam() == 4;
            OpSequence<> sequence(Choices(bytes), 1, saves ? file.path : std::string());
            sequence.run();
        } catch (const Mismatch& mismatch) {
            ADD_FAILURE() << mismatch.what();
        }
    }
}

// Long enough for the library to compact on its own and rebuild its property
// layout, which it does from a thousand pending entities on.
TEST_P(GraphLiteOpSequences, LongOnesAnswerAsTheModelDoes) {
    const std::vector<uint8_t> bytes = random_bytes(100 + GetParam(), 40000);
    try {
        OpSequence<> sequence(Choices(bytes), 512);
        sequence.run();
    } catch (const Mismatch& mismatch) {
        ADD_FAILURE() << mismatch.what();
    }
}

// Snapshots on their way to the readers. The writer waits when kAhead of them do,
// so on any machine all but the last few are read while it writes on.
class Queue {
public:
    void put(Frozen frozen) {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            room_.wait(lock, [this] { return waiting_.size() < kAhead; });
            waiting_.push_back(std::move(frozen));
        }
        ready_.notify_one();
    }

    void close() {
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        ready_.notify_all();
    }

    // False once closed and empty. What `out` held goes outside the lock, so that
    // releases meet the writer's and each other's.
    bool take(Frozen& out) {
        Frozen next;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            ready_.wait(lock, [this] { return closed_ || !waiting_.empty(); });
            if (waiting_.empty())
                return false;
            next = std::move(waiting_.front());
            waiting_.pop_front();
        }
        room_.notify_one();
        out = std::move(next);
        return true;
    }

private:
    static constexpr size_t kAhead = 4;

    std::mutex mutex_;
    std::condition_variable ready_;
    std::condition_variable room_;
    std::deque<Frozen> waiting_;
    bool closed_ = false;
};

TEST_P(GraphLiteOpSequences, SnapshotsAnswerOnOtherThreadsWhileTheSequenceGoesOn) {
    constexpr size_t kReaders = 3;
    constexpr size_t kSnapshots = 60;
    const uint64_t seed = 200 + GetParam();
    Queue queue;
    std::vector<std::string> failures(kReaders + 1);
    std::vector<size_t> read(kReaders, 0);
    const auto guarded = [&failures](size_t thread, auto&& body) {
        try {
            body();
        } catch (const Mismatch& mismatch) {
            failures[thread] = mismatch.what();
        }
    };
    std::vector<std::thread> readers;
    for (size_t reader = 0; reader < kReaders; ++reader)
        readers.emplace_back([&, reader] {
            const std::vector<uint8_t> bytes = random_bytes(seed * 1000 + reader, 200000);
            Choices choices(bytes);
            Once attempt;
            for (Frozen frozen; queue.take(frozen); ++read[reader])
                guarded(reader, [&] {
                    for (int again = 0; again < 2; ++again) {
                        agree(dump_sequence(frozen.graph.get()) == frozen.answers,
                              "a snapshot read beside the writer");
                        read_random(frozen.graph.get(), choices, attempt);
                    }
                    // One more reference, dropped here while the writer drops others.
                    graph_lite_graph* same = nullptr;
                    expect(graph_lite_snapshot(frozen.graph.get(), &same), GRAPH_LITE_OK,
                           "a snapshot of a snapshot");
                    graph_lite_graph_destroy(same);
                });
        });
    size_t taken = 0;
    guarded(kReaders, [&] {
        // Past its bytes a sequence goes on with additions: the count is reached.
        const std::vector<uint8_t> bytes = random_bytes(seed, 8000);
        OpSequence<> sequence{Choices(bytes), 64};
        for (unsigned made = 1; taken < kSnapshots; ++made) {
            sequence.step();
            if (made % 8 == 0)
                sequence.snapshot();
            for (Frozen& frozen : sequence.take_snapshots()) {
                queue.put(std::move(frozen));
                ++taken;
            }
        }
        sequence.run(); // what is left, and the last comparison
    });
    queue.close();
    size_t answered = 0;
    for (size_t reader = 0; reader < kReaders; ++reader) {
        readers[reader].join();
        answered += read[reader];
    }
    for (const std::string& failure : failures)
        EXPECT_EQ(failure, "");
    EXPECT_GE(taken, kSnapshots);
    EXPECT_EQ(answered, taken) << "a snapshot nobody read";
}

INSTANTIATE_TEST_SUITE_P(Seeds, GraphLiteOpSequences, ::testing::Range(uint64_t{1}, uint64_t{5}));

} // namespace
