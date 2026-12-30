// PROVEN_REFS and TRUSTED_REFS of index.ulix: indexer::ResolvedTables::proven_refs and
// `trusted_refs` of each record that has some.
#ifndef ULSP_ENGINE_SRC_CACHE_PROVEN_REFS_CODEC_HPP
#define ULSP_ENGINE_SRC_CACHE_PROVEN_REFS_CODEC_HPP

#include "engine/index/file_record.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::cache {

/// "" where no record has any.
std::string encode_proven_refs(const std::vector<indexer::RecordPtr>& records);

/// Those of each record, by its place among the `records` there are; `node_end`: one past the
/// last node of their graph. Throws CacheRejected.
std::map<std::uint32_t, std::vector<indexer::ProvenRef>>
decode_proven_refs(std::string_view bytes, std::uint32_t records, std::uint64_t node_end);

/// "" where no record has any.
std::string encode_trusted_refs(const std::vector<indexer::RecordPtr>& records);

/// As decode_proven_refs().
std::map<std::uint32_t, std::vector<std::uint32_t>> decode_trusted_refs(std::string_view bytes,
                                                                        std::uint32_t records);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_SRC_CACHE_PROVEN_REFS_CODEC_HPP
