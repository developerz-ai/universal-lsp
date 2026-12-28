// bytes -> calls through the C ABI, each made beside a plain model of maps
// (../op_sequence.hpp). Any answer that differs is a finding: a status, an
// issued id, the operation a batch was refused at, anything a read returns.
// Saving and loading have fuzzers of their own.
#include "../op_sequence.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    try {
        graph_lite_test::OpSequence<>(graph_lite_test::Choices({data, size}), 1).run();
    } catch (const graph_lite_test::Mismatch& mismatch) {
        std::fprintf(stderr, "%s\n", mismatch.what());
        std::abort();
    }
    return 0;
}
