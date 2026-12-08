// The protobuf wire format, the part SCIP needs: varints, length-delimited
// fields, packed repeated int32. Writer and a bounds-checked reader; a
// malformed message is a ProtobufError naming the offset, never a crash.
// Private to engine/src/index.
#ifndef ULSP_ENGINE_SRC_INDEX_PROTOBUF_HPP
#define ULSP_ENGINE_SRC_INDEX_PROTOBUF_HPP

#include "engine/core/error.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer::proto {

class ProtobufError final : public core::Error {
public:
    ProtobufError(std::string problem, std::string fix)
        : core::Error(core::ErrorCode::config, "protobuf", std::move(problem), std::move(fix)) {}
};

enum class Wire : std::uint8_t { varint = 0, fixed64 = 1, bytes = 2, fixed32 = 5 };

class Writer {
public:
    void varint(std::uint32_t field, std::uint64_t value);
    void bytes(std::uint32_t field, std::string_view value);
    /// A packed `repeated int32`.
    void packed(std::uint32_t field, const std::vector<std::int32_t>& values);

    const std::string& data() const noexcept { return out_; }

private:
    void raw_varint(std::uint64_t value);
    void tag(std::uint32_t field, Wire wire);

    std::string out_;
};

struct Field {
    std::uint32_t number = 0;
    Wire wire = Wire::varint;
    std::uint64_t value = 0;     // varint / fixed
    std::string_view bytes;      // length-delimited
};

class Reader {
public:
    explicit Reader(std::string_view data) : data_(data) {}

    /// The next field; false at the end. Throws ProtobufError on malformed input.
    bool next(Field& field);

    /// The int32 values of a packed (bytes) or single (varint) repeated field.
    static std::vector<std::int32_t> int32s(const Field& field);

private:
    std::uint64_t varint();

    std::string_view data_;
    std::size_t pos_ = 0;
};

} // namespace ulsp::indexer::proto

#endif // ULSP_ENGINE_SRC_INDEX_PROTOBUF_HPP
