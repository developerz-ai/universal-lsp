// The integrity half of a load: header, section table, placement, padding and
// every checksum, before any array is interpreted. The order of checks is the
// contract: magic, then VERSION (so a file from another version is refused
// before any of its fields are trusted), then the header hash, then sizes,
// then the table, then the bytes.
#include "mapped_file.hpp"
#include "persistence.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace graph_lite::internal {
namespace {

class Checker {
public:
    Checker(std::span<const unsigned char> bytes, const MappedFile* file, uint64_t* error_offset)
        : bytes_(bytes), size_(bytes.size()), file_(file), error_offset_(error_offset) {}

    graph_lite_status run(Layout* layout);

private:
    graph_lite_status fail(graph_lite_status status, uint64_t offset) {
        if (error_offset_)
            *error_offset_ = offset;
        return status;
    }

    graph_lite_status corrupt(uint64_t offset) { return fail(GRAPH_LITE_ERR_CORRUPT, offset); }

    // Whether the bytes up to `end` may be read, for a check that goes front to
    // back. Asked ahead, a part at a time: a call for each would be one for
    // every section of a small file, and one for all of it would read a huge
    // file that its first bytes refuse.
    [[nodiscard]] bool readable_to(uint64_t end) noexcept {
        if (file_ == nullptr || end <= readable_)
            return true;
        const uint64_t part = std::min(size_, std::max(end, readable_ + kReadAhead));
        if (!file_->readable(readable_, part - readable_))
            return false;
        readable_ = part;
        return true;
    }

    // Whether the padding [begin, end) may be read. It is at the end of what
    // precedes it, a section not yet read, so it is asked for alone. Gaps come in
    // file order, and one in a page asked for already needs no call: at most one
    // for each page of the file, however many sections it has.
    [[nodiscard]] bool padding_readable(uint64_t begin, uint64_t end) noexcept {
        if (file_ == nullptr || begin == end || end <= std::max(readable_, padding_))
            return true;
        if (!file_->readable(begin, end - begin))
            return false;
        padding_ = (end + kPageAlign - 1) / kPageAlign * kPageAlign; // no page is smaller
        return true;
    }

    // No verdict on the file, so no offset in it.
    graph_lite_status unreadable() { return fail(GRAPH_LITE_ERR_IO, 0); }

    // First non-zero byte in [begin, end), or end.
    [[nodiscard]] uint64_t first_nonzero(uint64_t begin, uint64_t end) const {
        while (begin < end && bytes_[begin] == 0)
            ++begin;
        return begin;
    }

    graph_lite_status header();
    graph_lite_status row(uint32_t index, uint32_t count, uint64_t* cursor, Layout* layout);
    graph_lite_status checksums(const Section& blocks);

    static constexpr uint64_t kReadAhead = uint64_t{1} << 20;

    std::span<const unsigned char> bytes_;
    uint64_t size_;
    const MappedFile* file_;
    uint64_t* error_offset_;
    uint64_t readable_ = 0; // every byte below may be read
    uint64_t padding_ = 0;  // the end of the last page asked for because of a gap in it
};

static_assert((uint64_t{1} << 20) % kBlockBytes == 0, "a part is checked by whole blocks");

graph_lite_status Checker::header() {
    if (!readable_to(std::min<uint64_t>(size_, kHeaderBytes)))
        return unreadable();
    if (const graph_lite_status status = verify_header(
            bytes_.first(std::min<size_t>(bytes_.size(), kHeaderBytes)), size_, error_offset_);
        status != GRAPH_LITE_OK)
        return status;
    const uint32_t count = load32(bytes_.data() + kCountOffset);
    if (count == 0 || count > (size_ - kHeaderBytes) / kRowBytes)
        return corrupt(kCountOffset);
    if (!readable_to(kHeaderBytes + uint64_t{count} * kRowBytes))
        return unreadable();
    if (load64(bytes_.data() + kTableHashOffset) !=
        hash_bytes(bytes_.data() + kHeaderBytes, count * kRowBytes))
        return corrupt(kHeaderBytes);
    return GRAPH_LITE_OK;
}

graph_lite_status Checker::row(uint32_t index, uint32_t count, uint64_t* cursor, Layout* layout) {
    const uint64_t at = kHeaderBytes + uint64_t{index} * kRowBytes;
    const unsigned char* r = bytes_.data() + at;
    const uint32_t kind = load32(r + kRowKind);
    const uint32_t flags = load32(r + kRowFlags);
    const uint64_t offset = load64(r + kRowOffset);
    const uint64_t length = load64(r + kRowLength);
    const uint32_t elem = load32(r + kRowElemSize);
    const uint64_t elements = load64(r + kRowCount);
    const bool last = index + 1 == count;

    if ((flags & ~kRequired) != 0)
        return corrupt(at + kRowFlags);
    if (const uint64_t bad = first_nonzero(at + kRowReserved, at + kRowReserved + 4);
        bad != at + kRowReserved + 4)
        return corrupt(bad);
    if (const uint64_t bad = first_nonzero(at + kRowTail, at + kRowBytes); bad != at + kRowBytes)
        return corrupt(bad);
    const bool known = kind >= 1 && kind <= kKnownKinds;
    if (known) {
        if ((flags & kRequired) == 0)
            return corrupt(at + kRowFlags);
        if (elem != elem_size_of(kind))
            return corrupt(at + kRowElemSize);
        if (layout->known[kind].row != 0 || (kind == static_cast<uint32_t>(Kind::Blocks)) != last)
            return corrupt(at + kRowKind);
    } else {
        // A section this reader cannot interpret but must not ignore: the file
        // needs a newer reader.
        if ((flags & kRequired) != 0)
            return fail(GRAPH_LITE_ERR_VERSION_MISMATCH, at + kRowKind);
        if (last)
            return corrupt(at + kRowKind);
        if (elem == 0)
            return corrupt(at + kRowElemSize);
    }
    if (elements > UINT64_MAX / elem || elements * elem != length)
        return corrupt(at + kRowLength);
    const uint64_t alignment = align_of_length(length);
    if (*cursor > UINT64_MAX - alignment)
        return corrupt(at + kRowOffset);
    const uint64_t expected = (*cursor + alignment - 1) / alignment * alignment;
    if (offset != expected || offset > size_)
        return corrupt(at + kRowOffset);
    if (length > size_ - offset)
        return corrupt(at + kRowLength);
    if (!padding_readable(*cursor, offset))
        return unreadable();
    if (const uint64_t bad = first_nonzero(*cursor, offset); bad != offset)
        return corrupt(bad);
    *cursor = offset + length;

    const Section section{kind, offset, length, elements, static_cast<size_t>(at)};
    if (known)
        layout->known[kind] = section;
    else
        layout->skipped.push_back(section);
    return GRAPH_LITE_OK;
}

graph_lite_status Checker::checksums(const Section& blocks) {
    if (file_ != nullptr && !file_->readable(blocks.offset, blocks.length))
        return unreadable();
    // Copied: its hashes are read through all that follows, and lie in pages that
    // can be lost again after they were asked for. 8 bytes a block, which is under
    // a sixteenth of the file: a section of one block takes a row of 64 bytes and,
    // aligned as it and the next one are, 64 more; any other block is 64 KiB.
    const std::span<const unsigned char> table =
        bytes_.subspan(static_cast<size_t>(blocks.offset), static_cast<size_t>(blocks.length));
    const std::vector<unsigned char> hashes(table.begin(), table.end());
    if (load64(bytes_.data() + blocks.row + kRowHash) != hash_bytes(hashes.data(), hashes.size()))
        return corrupt(blocks.offset);
    // Sections in file order: rows are in file order, and every row but the
    // block table owns a run of block hashes.
    uint64_t first_block = 0;
    const uint32_t count = load32(bytes_.data() + kCountOffset);
    for (uint32_t index = 0; index + 1 < count; ++index) {
        const unsigned char* r = bytes_.data() + kHeaderBytes + uint64_t{index} * kRowBytes;
        const uint64_t offset = load64(r + kRowOffset);
        const uint64_t length = load64(r + kRowLength);
        for (uint64_t at = 0; at < length;) {
            const uint64_t part = std::min(kReadAhead, length - at); // whole blocks, or the end
            if (!readable_to(offset + at + part))
                return unreadable();
            const uint64_t verdict =
                verify_section(bytes_.data() + offset + at, part, hashes.data() + 8 * first_block);
            if (verdict != kSectionIntact)
                return corrupt(offset + at + verdict * kBlockBytes);
            first_block += blocks_of(part);
            at += part;
        }
    }
    return GRAPH_LITE_OK;
}

graph_lite_status Checker::run(Layout* layout) {
    if (const graph_lite_status status = header(); status != GRAPH_LITE_OK)
        return status;
    const uint32_t count = load32(bytes_.data() + kCountOffset);
    uint64_t cursor = kHeaderBytes + uint64_t{count} * kRowBytes;
    uint64_t block_count = 0;
    for (uint32_t index = 0; index < count; ++index) {
        if (const graph_lite_status status = row(index, count, &cursor, layout);
            status != GRAPH_LITE_OK)
            return status;
        if (index + 1 < count)
            block_count +=
                blocks_of(load64(bytes_.data() + kHeaderBytes + index * kRowBytes + kRowLength));
    }
    if (cursor != size_)
        return corrupt(cursor);
    for (uint32_t kind = 1; kind <= kKnownKinds; ++kind)
        if (layout->known[kind].row == 0)
            return corrupt(kHeaderBytes);
    const Section& blocks = layout->known[static_cast<uint32_t>(Kind::Blocks)];
    if (blocks.count != block_count)
        return corrupt(blocks.row + kRowCount);
    if (const graph_lite_status status = checksums(blocks); status != GRAPH_LITE_OK)
        return status;
    layout->next_node = load64(bytes_.data() + kNextNodeOffset);
    layout->next_edge = load64(bytes_.data() + kNextEdgeOffset);
    return GRAPH_LITE_OK;
}

} // namespace

graph_lite_status verify_identity(std::span<const unsigned char> prefix, uint64_t* error_offset) {
    static constexpr unsigned char kMagic[8] = {'G', 'L', 'G', 'F', 'G', 'L', 'G', 'F'};
    const auto refuse = [error_offset](graph_lite_status status, uint64_t at) {
        if (error_offset)
            *error_offset = at;
        return status;
    };
    for (uint64_t i = 0; i < sizeof(kMagic); ++i) {
        if (i >= prefix.size())
            return refuse(GRAPH_LITE_ERR_CORRUPT, prefix.size());
        if (prefix[i] != kMagic[i])
            return refuse(GRAPH_LITE_ERR_CORRUPT, i);
    }
    if (prefix.size() < kVersionOffset + 2)
        return refuse(GRAPH_LITE_ERR_CORRUPT, prefix.size());
    const auto version =
        static_cast<uint16_t>(prefix[kVersionOffset] | prefix[kVersionOffset + 1] << 8);
    if (version != kFormatVersion)
        return refuse(GRAPH_LITE_ERR_VERSION_MISMATCH, kVersionOffset);
    return GRAPH_LITE_OK;
}

graph_lite_status verify_header(std::span<const unsigned char> prefix, uint64_t file_size,
                                uint64_t* error_offset) {
    if (const graph_lite_status status = verify_identity(prefix, error_offset);
        status != GRAPH_LITE_OK)
        return status;
    const auto corrupt = [error_offset](uint64_t at) {
        if (error_offset)
            *error_offset = at;
        return GRAPH_LITE_ERR_CORRUPT;
    };
    if (file_size < kHeaderBytes || prefix.size() < kHeaderBytes)
        return corrupt(std::min<uint64_t>(file_size, prefix.size()));
    const unsigned char* h = prefix.data();
    if (load64(h + kHeaderHashOffset) != hash_bytes(h, kHeaderHashOffset))
        return corrupt(0);
    if (h[kFlagsOffset] != 0 || h[kFlagsOffset + 1] != 0)
        return corrupt(kFlagsOffset);
    if (load64(h + kReservedOffset) != 0)
        return corrupt(kReservedOffset);
    const uint64_t declared = load64(h + kTotalSizeOffset);
    if (declared > file_size)
        return corrupt(file_size); // truncated: the first missing byte
    if (declared < file_size)
        return corrupt(kTotalSizeOffset);
    return GRAPH_LITE_OK;
}

graph_lite_status verify_layout(std::span<const unsigned char> bytes, const MappedFile* file,
                                Layout* layout, uint64_t* error_offset) {
    *layout = Layout{};
    return Checker(bytes, file, error_offset).run(layout);
}

} // namespace graph_lite::internal
