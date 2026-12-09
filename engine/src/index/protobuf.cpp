#include "index/protobuf.hpp"

namespace ulsp::indexer::proto {

void Writer::raw_varint(std::uint64_t value) {
    while (value >= 0x80) {
        out_ += static_cast<char>((value & 0x7FU) | 0x80U);
        value >>= 7U;
    }
    out_ += static_cast<char>(value);
}

void Writer::tag(std::uint32_t field, Wire wire) {
    raw_varint((static_cast<std::uint64_t>(field) << 3U) | static_cast<std::uint64_t>(wire));
}

void Writer::varint(std::uint32_t field, std::uint64_t value) {
    tag(field, Wire::varint);
    raw_varint(value);
}

void Writer::bytes(std::uint32_t field, std::string_view value) {
    tag(field, Wire::bytes);
    raw_varint(value.size());
    out_.append(value);
}

void Writer::packed(std::uint32_t field, const std::vector<std::int32_t>& values) {
    Writer inner;
    for (const std::int32_t v : values) {
        // int32 is sign-extended to 64 bits on the wire.
        inner.raw_varint(static_cast<std::uint64_t>(static_cast<std::int64_t>(v)));
    }
    bytes(field, inner.data());
}

std::uint64_t Reader::varint() {
    std::uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 7) {
        if (pos_ >= data_.size()) {
            throw ProtobufError("truncated varint at byte " + std::to_string(pos_),
                                "pass a complete protobuf file");
        }
        const auto byte = static_cast<std::uint8_t>(data_[pos_++]);
        if (shift == 63 && byte > 1) {
            throw ProtobufError("varint exceeds uint64 at byte " + std::to_string(pos_),
                                "pass a protobuf file");
        }
        value |= static_cast<std::uint64_t>(byte & 0x7FU) << shift;
        if ((byte & 0x80U) == 0) {
            return value;
        }
    }
    throw ProtobufError("varint longer than 10 bytes at byte " + std::to_string(pos_),
                        "pass a protobuf file");
}

bool Reader::next(Field& field) {
    if (pos_ >= data_.size()) {
        return false;
    }
    const std::uint64_t key = varint();
    field.number = static_cast<std::uint32_t>(key >> 3U);
    const auto wire = static_cast<std::uint8_t>(key & 7U);
    field.bytes = {};
    field.value = 0;
    const auto need = [&](std::size_t n) {
        if (data_.size() - pos_ < n) {
            throw ProtobufError("field " + std::to_string(field.number) +
                                    " overruns the input at byte " + std::to_string(pos_),
                                "pass a complete protobuf file");
        }
    };
    switch (wire) {
    case 0:
        field.wire = Wire::varint;
        field.value = varint();
        return true;
    case 1:
        field.wire = Wire::fixed64;
        need(8);
        pos_ += 8;
        return true;
    case 2: {
        field.wire = Wire::bytes;
        const std::uint64_t n = varint();
        need(n);
        field.bytes = data_.substr(pos_, n);
        pos_ += n;
        return true;
    }
    case 5:
        field.wire = Wire::fixed32;
        need(4);
        pos_ += 4;
        return true;
    default:
        throw ProtobufError("unsupported wire type " + std::to_string(wire) + " at byte " +
                                std::to_string(pos_),
                            "pass a protobuf file (groups are not supported)");
    }
}

std::vector<std::int32_t> Reader::int32s(const Field& field) {
    if (field.wire == Wire::varint) {
        return {static_cast<std::int32_t>(field.value)};
    }
    std::vector<std::int32_t> out;
    Reader inner(field.bytes);
    while (inner.pos_ < inner.data_.size()) {
        out.push_back(static_cast<std::int32_t>(inner.varint()));
    }
    return out;
}

} // namespace ulsp::indexer::proto
