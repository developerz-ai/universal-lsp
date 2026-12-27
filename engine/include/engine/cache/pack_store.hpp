// Packs: where a checkpoint's large sections live, so a checkpoint writes only
// what changed (docs/engine/cache.md §Checkpoint).
//
// A large section is stored as chunks — a whole section, or one chunk per
// copy-on-write segment of a read-model column — in immutable, append-only
// pack files beside index.ulix. Chunks are content-addressed (XXH3-128 +
// length): a checkpoint names a chunk an earlier pack already holds instead of
// writing it again, so an edit that appends a few rows rewrites the columns'
// tail segments, not the columns. index.ulix's PACKS section lists the packs
// and every section's chunks; once more than half of the named packs' bytes
// are dead, the live chunks are rewritten into one pack and the old ones go.
//
//   pack-<seq>.ulp   header 16 B: magic "ULPK\0\r\n\x1a", u32 ulix_format,
//                    u32 0; then chunks, each 8-byte aligned. No checksums of
//                    its own: index.ulix holds every chunk's hash, verified
//                    before any chunk is used.
//
// Each chunk is contiguous in its mapping, so a single-chunk section is read
// zero-copy exactly like an inline ulix section, and a chunked column adopts
// its chunks as copy-on-write segments.
#ifndef ULSP_ENGINE_CACHE_PACK_STORE_HPP
#define ULSP_ENGINE_CACHE_PACK_STORE_HPP

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/file_identity.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"

#include <cstdint>
#include <filesystem>
#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ulsp::cache {

struct ChunkRef {
    /// Index into PackIndex::packs.
    std::uint32_t pack = 0;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    core::Hash128 hash;

    friend bool operator==(const ChunkRef&, const ChunkRef&) = default;
};

struct PackedSection {
    std::uint32_t id = 0;
    std::vector<ChunkRef> chunks;

    friend bool operator==(const PackedSection&, const PackedSection&) = default;
};

struct PackFile {
    /// File name in the cache directory: pack-<seq>.ulp.
    std::string file;
    std::uint64_t bytes = 0;
    /// The very file this process wrote or opened under that name. Not stored: the numbers start
    /// over in a directory that was made anew, and another writer's can be as long.
    std::optional<core::FileIdentity> identity{};

    friend bool operator==(const PackFile&, const PackFile&) = default;
};

/// What index.ulix's PACKS section holds.
struct PackIndex {
    std::vector<PackFile> packs;
    std::vector<PackedSection> sections;

    friend bool operator==(const PackIndex&, const PackIndex&) = default;
};

std::string encode_pack_index(const PackIndex& index);
/// Throws CacheRejected for anything malformed (a chunk outside its pack, a
/// pack name that is not plain).
PackIndex decode_pack_index(std::string_view bytes);

/// Leaves out the sections that need a pack `dir` no longer holds: deleted since, or replaced by
/// another writer's of the same name (`PackFile::identity`).
void forget_lost(const std::filesystem::path& dir, PackIndex& index);

/// Writes one checkpoint's packed sections. Chunks no live pack of `previous`
/// holds are streamed into `pack-<sequence>.ulp` as they are added (nothing is
/// buffered: the caller's views need only live through the call). Caller holds
/// the writer lock.
class PackWriter {
public:
    PackWriter(std::filesystem::path dir, std::uint64_t sequence, PackIndex previous);

    /// Section `id` as one chunk.
    void add(std::uint32_t id, std::string_view bytes);

    /// Section `id` as these chunks, in order.
    void add_chunks(std::uint32_t id, std::span<const std::string_view> chunks);

    /// Section `id` exactly as the previous checkpoint stored it — neither
    /// encoded nor hashed again. InvariantError when it had none, IoError when
    /// its pack is gone.
    void keep(std::uint32_t id);

    /// Whether the previous checkpoint stored section `id`.
    bool had(std::uint32_t id) const noexcept;

    /// Publishes the new pack (atomically; `fault("pack")` first) when it holds
    /// anything, compacting first when more than half of the named packs is
    /// dead. Returns what index.ulix must name.
    PackIndex finish(const FaultHook& fault);

    /// Bytes of the new pack (0 until `finish`, and when nothing was new).
    std::uint64_t written() const noexcept { return written_; }

private:
    ChunkRef put(std::string_view bytes);
    ChunkRef append(std::string_view bytes, const core::Hash128& hash);
    /// Copies every chunk that lives in an old pack into the new one.
    void compact();

    struct Key {
        core::Hash128 hash;
        std::uint64_t length = 0;

        friend bool operator==(const Key&, const Key&) = default;
    };

    struct KeyHash {
        std::size_t operator()(const Key& k) const noexcept {
            return static_cast<std::size_t>(k.hash.low ^ (k.length * 0x9e3779b97f4a7c15ULL));
        }
    };

    std::filesystem::path dir_;
    PackFile fresh_;
    PackIndex previous_;
    std::vector<PackedSection> sections_;
    std::unordered_map<Key, ChunkRef, KeyHash> known_;
    std::unique_ptr<AtomicWriter> out_;
    std::uint64_t written_ = 0;
};

/// A checkpoint's index.ulix with its packs, mapped. Inline sections and
/// single-chunk packed sections read the same way (`section`); a chunked
/// column reads by `chunks`. Opening maps every named pack — a concurrent
/// writer's cleanup can no longer take one away — and verifies index.ulix;
/// `verify_packs` checks every chunk's hash (what `CheckpointReader::load`
/// runs before trusting a byte of them).
class CheckpointFile {
public:
    /// A pack index.ulix names is missing (a concurrent cleanup, or damage).
    class PackGone final : public CacheRejected {
    public:
        using CacheRejected::CacheRejected;
    };

    /// Throws CacheRejected for a missing or malformed index or pack. A pack
    /// that vanishes under a concurrent checkpoint is retried against the newer
    /// index.ulix; PackGone once that keeps happening.
    static std::shared_ptr<const CheckpointFile> open(const std::filesystem::path& dir);

    void verify_packs() const;
    /// verify_packs for these sections' chunks only.
    void verify_sections(std::initializer_list<std::uint32_t> ids) const;

    /// Inline, or a packed section of exactly one chunk; nullopt when absent.
    std::optional<std::string_view> section(std::uint32_t id) const;

    /// A required section; CacheRejected when absent or chunked.
    std::string_view require(std::uint32_t id, std::string_view name) const;

    /// A packed section's chunks (an inline section is one chunk).
    std::vector<std::string_view> chunks(std::uint32_t id, std::string_view name) const;

    const UlixFile& index() const noexcept { return index_; }

    const PackIndex& packs() const noexcept { return packs_; }

    /// index.ulix and every pack, in bytes.
    std::uint64_t size() const noexcept;

private:
    CheckpointFile(UlixFile index, PackIndex packs, std::vector<core::MappedFile> mapped)
        : index_(std::move(index)), packs_(std::move(packs)), mapped_(std::move(mapped)) {}

    static std::shared_ptr<const CheckpointFile> open_once(const std::filesystem::path& dir);
    std::string_view bytes(const ChunkRef& c) const;
    void verify(const PackedSection& s) const;
    const PackedSection* packed(std::uint32_t id) const;

    UlixFile index_;
    PackIndex packs_;
    std::vector<core::MappedFile> mapped_;
};

/// The section of index.ulix that holds the PackIndex.
inline constexpr std::uint32_t packs_section = 11;

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_PACK_STORE_HPP
