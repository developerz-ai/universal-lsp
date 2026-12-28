// The operation sequences of op_sequence.hpp with memory refused: each call is
// made with its first allocation refused, then its second, and so on, until it
// goes through. After every refusal the graph answers what it did before, and
// at the end nothing is left allocated. Its own binary: alloc_probe.hpp
// overrides operator new process-wide.
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "op_sequence.hpp"
#include "persistence_temp_file.h"
#include "store.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <random>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace graph_lite_test;

struct Refusals {
    uint64_t calls = 0;
    uint64_t refused = 0;
};

// Memory runs out at the n-th allocation, and stays out or comes back: a call
// that tries something smaller next must survive both. One or the other for a
// whole sequence: a call that can do without the one it was refused goes through,
// and is done, with the allocations after it never refused. Only a sweep in which
// memory stays out comes to those.
struct RefuseEach {
    Refusals* tally;
    bool once;

    template <typename Call, typename Unchanged>
    graph_lite_status operator()(Call&& call, Unchanged&& unchanged) {
        constexpr int kMost = 20000;
        ++tally->calls;
        for (int nth = 1; nth < kMost; ++nth) {
            graph_lite_status status = GRAPH_LITE_OK;
            {
                const AllocProbe::Scope refusal(nth, once);
                status = call();
            }
            if (status != GRAPH_LITE_ERR_OUT_OF_MEMORY)
                return status;
            ++tally->refused;
            unchanged();
        }
        throw Mismatch("a call that never went through");
    }

    // A reference to a text for each cell that holds one, and none left over from
    // a call that was refused: the graph would keep that text for nobody.
    void settled(const graph_lite_graph* g, const Shadow& shadow) const {
        uint64_t texts = 0;
        const auto count = [&texts](const auto& owners) {
            for (const auto& [id, owner] : owners)
                for (const auto& [key, value] : owner.properties)
                    texts += std::holds_alternative<std::string>(value) ? 1U : 0U;
        };
        count(shadow.nodes);
        count(shadow.edges);
        agree(g->properties.text_references() == texts, "the texts a graph holds");
    }
};

TEST(GraphLiteOpSequenceAlloc, ARefusedCallChangesNothingAndLeaksNothing) {
    const TempFile file("sequence.bin");
    Refusals tally;
    std::mt19937_64 rng(77);
    for (int sequences = 0; sequences < 48; ++sequences) {
        SCOPED_TRACE("sequence " + std::to_string(sequences));
        std::vector<uint8_t> bytes(400);
        for (uint8_t& byte : bytes)
            byte = static_cast<uint8_t>(rng());
        std::string failure;
        failure.reserve(256);
        const bool saves = kReplacesFiles && sequences % 4 == 0;
        const std::string path = saves ? file.path : std::string();
        const bool once = sequences % 8 >= 4; // of those that save, every other one
        const int64_t live = AllocProbe::live();
        try {
            OpSequence<RefuseEach> sequence(Choices(bytes), 1, path, RefuseEach{&tally, once});
            sequence.run();
            sequence.reload(); // the bytes ask for one seldom, and a refused load has most to free
        } catch (const Mismatch& mismatch) {
            failure = mismatch.what();
        }
        EXPECT_EQ(failure, "");
        EXPECT_EQ(AllocProbe::live(), live) << "allocations that outlived every handle";
        std::filesystem::remove(file.path);
    }
    EXPECT_GT(tally.refused, tally.calls) << "too few allocations refused to mean anything";
}

} // namespace
