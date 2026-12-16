#include "engine/cache/facts_store.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/facts_codec.hpp"

#include <system_error>
#include <unordered_set>
#include <utility>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;
using analysis::extract::FactsKey;
using analysis::extract::FactsKeyHash;

constexpr std::uint32_t entries_section = 1;

bool plain_name(std::string_view name) {
    return name.starts_with("facts-") && name.ends_with(".ulf") &&
           name.find('/') == std::string_view::npos;
}

} // namespace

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
    // Segments a concurrent writer's cleanup removed no longer count.
    std::error_code ec;
    std::erase_if(previous, [&](const FactsSegment& s) { return !fs::exists(dir / s.file, ec); });
    std::size_t total = 0;
    std::size_t dead = 0;
    std::unordered_set<FactsKey, FactsKeyHash> stored;
    for (const auto& s : previous) {
        for (const auto& k : s.keys) {
            ++total;
            if (live.contains(k)) {
                stored.insert(k);
            } else {
                ++dead;
            }
        }
    }
    FactsWrite out;
    out.compacted = total != 0 && dead * 2 > total;
    if (out.compacted) {
        previous.clear();
        stored.clear();
    }
    FactsSegment fresh;
    fresh.file = "facts-" + std::to_string(sequence) + ".ulf";
    ByteWriter w;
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
    w.u32(static_cast<std::uint32_t>(unique.size()));
    for (const auto* ex : unique) {
        encode_extracted(w, *ex);
        fresh.keys.push_back(ex->key);
    }
    UlixWriter ulix;
    ulix.add(entries_section, w.take());
    const std::string bytes = ulix.bytes();
    write_atomic(dir / fresh.file, bytes);
    fresh.bytes = bytes.size();
    out.written = bytes.size();
    out.segments.push_back(std::move(fresh));
    return out;
}

std::uint64_t read_facts(const fs::path& dir, const std::vector<FactsSegment>& segments,
                         FactsMap& out, const std::shared_ptr<indexer::DecodeHealth>& health) {
    /// What a lazy entry keeps alive: its bytes, and whom it reports to.
    struct Mapped {
        UlixFile file;
        std::shared_ptr<indexer::DecodeHealth> health;
    };

    std::uint64_t bytes = 0;
    for (const auto& s : segments) {
        if (!plain_name(s.file)) {
            throw CacheRejected("cache::read_facts", "segment name '" + s.file + "' is not plain");
        }
        // Kept mapped by every entry it holds: their facts decode on first use.
        const auto mapped =
            std::make_shared<const Mapped>(Mapped{UlixFile::open(dir / s.file), health});
        const UlixFile& file = mapped->file;
        ByteReader r(file.require(entries_section, "FACTS entries"), s.file);
        const auto n = r.count(16 + 8);
        if (n != s.keys.size()) {
            r.fail(std::to_string(n) + " entries, the index lists " +
                   std::to_string(s.keys.size()));
        }
        for (std::uint32_t i = 0; i < n; ++i) {
            auto ex = decode_extracted(r, mapped, health.get());
            if (!(ex->key == s.keys[i])) {
                r.fail("entry " + std::to_string(i) + " is not the key the index lists");
            }
            const FactsKey key = ex->key;
            out.emplace(key, std::move(ex));
        }
        r.expect_done();
        bytes += file.size();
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
        if (!plain_name(s.file)) {
            r.fail("segment name '" + s.file + "' is not plain");
        }
    }
    r.expect_done();
    return out;
}

} // namespace ulsp::cache
