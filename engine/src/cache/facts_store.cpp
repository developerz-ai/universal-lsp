#include "engine/cache/facts_store.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/facts_codec.hpp"

#include <algorithm>
#include <cstddef>
#include <system_error>
#include <unordered_set>
#include <utility>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;
using analysis::extract::FactsKey;
using analysis::extract::FactsKeyHash;

constexpr std::uint32_t entries_section = 1;

/// Every checkpoint of a changed file adds a segment, of some KiB for one save. Whoever loads the
/// cache opens them all, so once there are this many small ones they are written as one.
constexpr std::size_t most_small_segments = 64;
constexpr std::uint64_t small_segment = std::uint64_t{64} << 10U;

bool is_small(const FactsSegment& s) noexcept {
    return s.bytes < small_segment;
}

} // namespace

bool is_segment_name(std::string_view name) noexcept {
    return name.starts_with("facts-") && name.ends_with(".ulf") &&
           name.find('/') == std::string_view::npos;
}

EncodedSegment encode_segment(std::span<const indexer::Extracted* const> facts) {
    EncodedSegment out;
    out.keys.reserve(facts.size());
    ByteWriter w;
    w.u32(static_cast<std::uint32_t>(facts.size()));
    for (const auto* ex : facts) {
        encode_extracted(w, *ex);
        out.keys.push_back(ex->key);
    }
    UlixWriter ulix;
    ulix.add(entries_section, w.take());
    out.bytes = ulix.bytes();
    return out;
}

FactsSegment store_segment(const fs::path& dir, std::uint64_t sequence, EncodedSegment encoded,
                           const FaultHook& fault) {
    FactsSegment out{"facts-" + std::to_string(sequence) + ".ulf", std::move(encoded.keys),
                     encoded.bytes.size()};
    write_atomic(dir / out.file, encoded.bytes, fault);
    return out;
}

FactsWrite write_facts(const fs::path& dir, std::uint64_t sequence,
                       const std::vector<indexer::RecordPtr>& records,
                       std::vector<FactsSegment> previous, const indexer::FactsLookup& base,
                       const FaultHook& fault) {
    if (fault) {
        fault("facts");
    }
    // The facts this checkpoint must be able to answer for, base excluded.
    std::unordered_map<FactsKey, const indexer::Extracted*, FactsKeyHash> live;
    for (const auto& rec : records) {
        if (!rec->is_config() && !(base && base(rec->extracted->key) != nullptr)) {
            live.emplace(rec->extracted->key, rec->extracted.get());
        }
    }
    // Segments a concurrent writer's cleanup removed no longer count, nor does one that
    // writer has given the name of a removed one: its size tells it apart.
    std::error_code ec;
    std::erase_if(previous, [&](const FactsSegment& s) {
        return fs::file_size(dir / s.file, ec) != s.bytes || ec;
    });
    std::size_t total = 0;
    std::size_t dead = 0;
    for (const auto& s : previous) {
        total += s.keys.size();
        dead += static_cast<std::size_t>(
            std::ranges::count_if(s.keys, [&](const FactsKey& k) { return !live.contains(k); }));
    }
    FactsWrite out;
    out.compacted = total != 0 && dead * 2 > total;
    if (out.compacted) {
        previous.clear();
    } else if (std::ranges::count_if(previous, is_small) >=
               static_cast<std::ptrdiff_t>(most_small_segments)) {
        std::erase_if(previous, is_small);
    }
    std::unordered_set<FactsKey, FactsKeyHash> stored;
    for (const auto& s : previous) {
        stored.insert(s.keys.begin(), s.keys.end());
    }
    std::vector<const indexer::Extracted*> unique;
    for (const auto& [key, ex] : live) {
        if (!stored.contains(key)) {
            unique.push_back(ex);
        }
    }
    out.segments = std::move(previous);
    if (unique.empty()) {
        return out;
    }
    out.segments.push_back(store_segment(dir, sequence, encode_segment(unique), fault));
    out.written = out.segments.back().bytes;
    return out;
}

std::uint64_t read_segment(const fs::path& dir, const std::string& file,
                           const std::shared_ptr<indexer::DecodeHealth>& health,
                           const EachEntry& each) {
    /// What a lazy entry keeps alive: its bytes, and whom it reports to.
    struct Mapped {
        UlixFile file;
        std::shared_ptr<indexer::DecodeHealth> health;
    };

    if (!is_segment_name(file)) {
        throw CacheRejected("cache::read_facts", "segment name '" + file + "' is not plain");
    }
    // Kept mapped by every entry it holds: their facts decode on first use.
    const auto mapped = std::make_shared<const Mapped>(Mapped{UlixFile::open(dir / file), health});
    ByteReader r(mapped->file.require(entries_section, "FACTS entries"), file);
    const auto n = r.count(16 + 8);
    for (std::uint32_t i = 0; i < n; ++i) {
        each(decode_extracted(r, mapped, health.get()));
    }
    r.expect_done();
    return mapped->file.size();
}

std::uint64_t read_facts(const fs::path& dir, const std::vector<FactsSegment>& segments,
                         FactsMap& out, const std::shared_ptr<indexer::DecodeHealth>& health) {
    std::uint64_t bytes = 0;
    for (const auto& s : segments) {
        std::size_t at = 0;
        bytes +=
            read_segment(dir, s.file, health, [&](std::shared_ptr<const indexer::Extracted> ex) {
                if (at == s.keys.size() || !(ex->key == s.keys[at])) {
                    throw CacheRejected("cache::read_facts", s.file + ": entry " +
                                                                 std::to_string(at) +
                                                                 " is not the key the index lists");
                }
                out.emplace(s.keys[at++], std::move(ex));
            });
        if (at != s.keys.size()) {
            throw CacheRejected("cache::read_facts", s.file + ": " + std::to_string(at) +
                                                         " entries, the index lists " +
                                                         std::to_string(s.keys.size()));
        }
    }
    return bytes;
}

std::string encode_segments(const std::vector<FactsSegment>& segments) {
    ByteWriter w;
    w.u32(static_cast<std::uint32_t>(segments.size()));
    for (const auto& s : segments) {
        w.str(s.file);
        w.u64(s.bytes);
        w.pods(s.keys);
    }
    return w.take();
}

std::vector<FactsSegment> decode_segments(std::string_view bytes) {
    ByteReader r(bytes, "FACTS");
    std::vector<FactsSegment> out(r.count(1 + 8 + 4));
    for (auto& s : out) {
        s.file = std::string(r.str());
        s.bytes = r.u64();
        s.keys = r.pods<FactsKey>();
        if (!is_segment_name(s.file)) {
            r.fail("segment name '" + s.file + "' is not plain");
        }
    }
    r.expect_done();
    return out;
}

} // namespace ulsp::cache
