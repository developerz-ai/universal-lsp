// Where the facts of a cache's entry are in its bytes. By the codec: a test that walks an entry by
// itself reads the next format as the last one.
#ifndef ULSP_TESTS_ENGINE_INDEX_STORED_BODY_HPP
#define ULSP_TESTS_ENGINE_INDEX_STORED_BODY_HPP

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/index/file_record.hpp"

#include <memory>
#include <string_view>

namespace ulsp::test {

/// The encoded facts of the entry `in` is at, in the bytes it reads; `in` is at the next one then.
inline std::string_view stored_body(cache::ByteReader& in) {
    const auto held_by_caller = std::make_shared<const int>(0);
    const auto entry = cache::decode_extracted(in, held_by_caller);
    return entry->encoded_body();
}

} // namespace ulsp::test

#endif // ULSP_TESTS_ENGINE_INDEX_STORED_BODY_HPP
