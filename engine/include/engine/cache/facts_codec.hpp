// FileFacts and their text digests to bytes and back, column by column, each
// column delta + varint encoded (engine/cache/column_codec.hpp). Values are not
// range-checked beyond what decoding needs: an entry is only ever read back
// by the binary that wrote it — the extractor version in its key, which folds
// in the engine version, guarantees that.
#ifndef ULSP_ENGINE_CACHE_FACTS_CODEC_HPP
#define ULSP_ENGINE_CACHE_FACTS_CODEC_HPP

#include "engine/cache/byte_codec.hpp"
#include "engine/index/file_record.hpp"

#include <memory>

namespace ulsp::cache {

void encode_extracted(ByteWriter& out, const indexer::Extracted& extracted);

/// Throws CacheRejected for a truncated entry or columns of unequal length.
std::shared_ptr<const indexer::Extracted> decode_extracted(ByteReader& in);

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_FACTS_CODEC_HPP
