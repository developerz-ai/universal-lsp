// Shared by the libFuzzer targets: a 64-byte aligned copy of the input (the
// loader's precondition — a file mapping is page aligned), and an in-memory
// save/load pair over the library's internal encoder and decoder, so a run
// costs no filesystem round trip.
#pragma once

#include "graph-lite.h"

#include "persistence.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <vector>

namespace fuzz {

// Any deviation from the contract is a finding: crash loudly.
[[noreturn]] inline void violated() {
    std::abort();
}

struct AlignedFree {
    void operator()(unsigned char* p) const { ::operator delete[](p, std::align_val_t{64}); }
};

class AlignedBytes {
public:
    AlignedBytes(const uint8_t* data, size_t size)
        : bytes_(static_cast<unsigned char*>(
              ::operator new[](size == 0 ? 1 : size, std::align_val_t{64}))),
          size_(size) {
        if (size > 0)
            std::memcpy(bytes_.get(), data, size);
    }

    [[nodiscard]] std::span<const unsigned char> span() const { return {bytes_.get(), size_}; }

private:
    std::unique_ptr<unsigned char[], AlignedFree> bytes_;
    size_t size_;
};

struct GraphFree {
    void operator()(graph_lite_graph* g) const { graph_lite_graph_destroy(g); }
};

using Graph = std::unique_ptr<graph_lite_graph, GraphFree>;

// decode() over an owned aligned copy; the graph keeps the copy alive.
inline graph_lite_status load(std::span<const unsigned char> bytes, Graph* out, uint64_t* offset) {
    auto copy = std::make_shared<AlignedBytes>(bytes.data(), bytes.size());
    graph_lite_graph* raw = nullptr;
    const graph_lite_status status =
        graph_lite::internal::decode(copy->span(), nullptr, copy, &raw, offset, nullptr);
    if ((status == GRAPH_LITE_OK) != (raw != nullptr))
        violated(); // published exactly when OK
    out->reset(raw);
    return status;
}

inline std::vector<unsigned char> save(const graph_lite_graph* graph) {
    return graph_lite::internal::encode(*graph);
}

// Recomputes every checksum a mutated image carries, wherever its own rows
// say they are, so a mutation reaches the structural checks instead of dying
// at the first hash. Rows pointing out of bounds are left alone: the loader
// refuses those on its own.
inline void reseal(std::vector<unsigned char>& b) {
    using namespace graph_lite::internal;
    if (b.size() < kHeaderBytes)
        return;
    const uint64_t rows = load32(b.data() + kCountOffset);
    if (rows == 0 || rows > (b.size() - kHeaderBytes) / kRowBytes)
        return;
    const auto fits = [&](uint64_t offset, uint64_t length) {
        return offset <= b.size() && length <= b.size() - offset;
    };
    unsigned char* last = b.data() + kHeaderBytes + (rows - 1) * kRowBytes;
    const uint64_t blocks = load64(last + kRowOffset);
    const uint64_t blocks_length = load64(last + kRowLength);
    if (!fits(blocks, blocks_length))
        return;
    uint64_t first = 0;
    for (uint64_t i = 0; i + 1 < rows; ++i) {
        unsigned char* row = b.data() + kHeaderBytes + i * kRowBytes;
        const uint64_t offset = load64(row + kRowOffset);
        const uint64_t length = load64(row + kRowLength);
        const uint64_t count = blocks_of(length);
        if (!fits(offset, length) || first > blocks_length / 8 || count > blocks_length / 8 - first)
            return;
        store64(row + kRowHash,
                hash_section(b.data() + offset, length, b.data() + blocks + 8 * first));
        first += count;
    }
    store64(last + kRowHash, hash_bytes(b.data() + blocks, static_cast<size_t>(blocks_length)));
    store64(b.data() + kTableHashOffset, hash_bytes(b.data() + kHeaderBytes, rows * kRowBytes));
    store64(b.data() + kHeaderHashOffset, hash_bytes(b.data(), kHeaderHashOffset));
}

} // namespace fuzz
