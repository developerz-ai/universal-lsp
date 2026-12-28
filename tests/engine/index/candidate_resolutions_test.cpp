// Candidate edges in RESOLVE (engine/cache/resolve_codec.hpp): each distinct set once, every edge
// back as it was, and nothing read past the end or allocated past the file's size, whatever the
// bytes say. Those of a graph: candidate_sets_test.cpp.
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "resolutions.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;

std::vector<analysis::resolve::FileResolution> resolutions() {
    using analysis::extract::kNone;
    std::vector<analysis::resolve::FileResolution> files(3);
    const auto calls = [](std::uint32_t from, analysis::resolve::SymRef to, std::uint16_t of) {
        return analysis::resolve::ResolvedEdge{from, to, EdgeKind::calls_candidate,
                                               Provenance::heuristic, of};
    };
    for (std::uint32_t f = 0; f < 3; ++f) {
        for (const std::uint32_t from : {0U, 1U, 7U, kNone}) {
            files[f].edges.push_back(calls(from, {0, 4}, 3));
            files[f].edges.push_back(calls(from, {1, 2}, 3));
            files[f].edges.push_back(calls(from, {1, kNone}, 3));
        }
        files[f].edges.insert(files[f].edges.begin() + 1,
                              {0, {0, 9}, EdgeKind::reads, Provenance::resolved});
        files[f].consulted = {"status_code"};
    }
    files[2].edges.push_back(calls(kNone, {2, 5}, 2));
    files[2].edges.push_back(calls(kNone, {2, 6}, 2));
    return files;
}

TEST(EngineCandidateSets, ResolutionsShareTheirSetsAndComeBackInOrder) {
    const auto files = resolutions();
    EXPECT_EQ(decode_resolutions(cache::encode_resolutions(files)), files);
    // Fifty users more: a source and a number each, not the 34 targets again.
    const auto users = [](std::uint32_t n) {
        analysis::resolve::FileResolution file;
        for (std::uint32_t from = 0; from < n; ++from) {
            for (std::uint32_t to = 0; to < 34; ++to) {
                file.edges.push_back({from,
                                      {0, 100 + to * 37},
                                      EdgeKind::reads_candidate,
                                      Provenance::heuristic,
                                      34});
            }
        }
        std::string scratch;
        const auto bytes = cache::encode_resolutions(std::array{file});
        return cache::decode_cold_block(bytes, scratch).size();
    };
    EXPECT_LE(users(51) - users(1), 50U * 2U);
}

TEST(EngineCandidateSets, ASetPastItsLimitIsSeveral) {
    analysis::resolve::FileResolution file;
    for (std::uint32_t to = 0; to < 2500; ++to) {
        file.edges.push_back({1, {0, to}, EdgeKind::reads_candidate, Provenance::heuristic, 32});
    }
    const std::vector files{file};
    EXPECT_EQ(decode_resolutions(cache::encode_resolutions(files)), files);
}

TEST(EngineCandidateSets, NoChangedByteOfResolutionsIsReadPastTheEnd) {
    std::string scratch;
    const auto block = cache::encode_resolutions(resolutions());
    const std::string plain(cache::decode_cold_block(block, scratch));
    std::array<std::size_t, 2> seen{}; // refused, decoded
    const auto decode = [&](const std::string& changed, const std::string& what) {
        try {
            const std::string tag(1, '\0'); // of a block that is not compressed
            const auto files = decode_resolutions(tag + changed);
            ++seen[1];
            for (const auto& file : files) {
                EXPECT_LE(file.edges.size(), 1024 * changed.size()) << what;
                for (const auto& edge : file.edges) {
                    EXPECT_LT(edge.to.file, files.size()) << what;
                    EXPECT_LE(edge.kind, analysis::graph::kLastEdgeKind) << what;
                }
            }
        } catch (const cache::CacheRejected&) {
            ++seen[0];
        }
    };
    for (std::size_t at = 0; at < plain.size(); ++at) {
        for (const char mask : {'\x01', '\x02', '\x40', '\x80', '\xff'}) {
            auto changed = plain;
            changed[at] = static_cast<char>(changed[at] ^ mask);
            decode(changed, "byte " + std::to_string(at));
        }
    }
    std::mt19937 random(20261222); // NOLINT(cert-msc32-c,cert-msc51-cpp): the same every run
    for (int trial = 0; trial < 4000; ++trial) {
        auto changed = plain;
        for (int n = 0; n < 3; ++n) {
            changed[random() % changed.size()] = static_cast<char>(random() % 8);
        }
        decode(changed, "trial " + std::to_string(trial));
    }
    EXPECT_GT(seen[0], 1000U);
    EXPECT_GT(seen[1], 0U) << "a definition's number may be any";
}

} // namespace
} // namespace ulsp::test
