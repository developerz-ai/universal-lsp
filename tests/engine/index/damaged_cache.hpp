// A cache that passes every checksum and cannot be decoded: what a layout change
// without a new `ulix_format` ships (0.4.0 over a 0.3.0 cache). Each facts
// entry's body is overwritten in place and its segment written anew, so only
// the first decode of an entry — lazy, long after the cache was opened — finds
// out.
#ifndef ULSP_TESTS_ENGINE_INDEX_DAMAGED_CACHE_HPP
#define ULSP_TESTS_ENGINE_INDEX_DAMAGED_CACHE_HPP

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/ulix.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

namespace ulsp::test {

/// Damages every facts entry stored in `cache_dir`; how many.
inline std::size_t damage_facts(const std::filesystem::path& cache_dir) {
    constexpr std::uint32_t entries_section = 1; // facts_store.cpp
    std::size_t damaged = 0;
    for (const auto& file : std::filesystem::directory_iterator(cache_dir)) {
        if (file.path().extension() != ".ulf") {
            continue;
        }
        std::string section;
        {
            const auto ulix = cache::UlixFile::open(file.path());
            const std::string_view stored = ulix.require(entries_section, "FACTS entries");
            section = std::string(stored);
            cache::ByteReader in(stored, "FACTS entries");
            const auto n = in.u32();
            for (std::uint32_t i = 0; i < n; ++i) {
                (void)in.u64(); // FactsKey: content hash, extractor version
                (void)in.u64();
                (void)in.u64();
                (void)in.str(); // summary: language, defs, flags
                (void)in.u32();
                (void)in.u8();
                (void)in.str(); // failure
                (void)in.str(); // the words of its code
                (void)in.str(); // the docs of its definitions
                (void)in.str(); // where its comments and strings are
                const std::string_view body = in.str();
                section.replace(static_cast<std::size_t>(body.data() - stored.data()), body.size(),
                                std::string(body.size(), '\xff'));
                ++damaged;
            }
            in.expect_done();
        }
        cache::UlixWriter out;
        out.add(entries_section, std::move(section));
        cache::write_atomic(file.path(), out.bytes());
    }
    return damaged;
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_INDEX_DAMAGED_CACHE_HPP
