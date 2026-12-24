// The C and C++ tables of an encoded FileFacts (facts_codec.cpp).
#ifndef ULSP_ENGINE_SRC_CACHE_CPP_FACTS_CODEC_HPP
#define ULSP_ENGINE_SRC_CACHE_CPP_FACTS_CODEC_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/cache/column_codec.hpp"

namespace ulsp::cache::detail {

void encode_cpp(ByteWriter& out, const analysis::extract::FileFacts& f);

/// After the definitions, references and imports its rows name. `f.cpp` is allocated only
/// for a file that has some.
void decode_cpp(ByteReader& in, analysis::extract::FileFacts& f, bool include_once);

} // namespace ulsp::cache::detail

#endif // ULSP_ENGINE_SRC_CACHE_CPP_FACTS_CODEC_HPP
