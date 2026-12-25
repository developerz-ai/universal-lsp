#include "engine/core/error.hpp"
#include "engine/transport/framing.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace {

using ulsp::core::InvariantError;
using ulsp::core::ProtocolError;
using ulsp::transport::encode_frame;
using ulsp::transport::FrameDecoder;
using ulsp::transport::Framing;

std::vector<std::string> drain(FrameDecoder& decoder) {
    std::vector<std::string> bodies;
    while (auto body = decoder.next()) {
        bodies.push_back(std::move(*body));
    }
    return bodies;
}

/// Feeds `bytes` in pieces of `step` and collects every body.
std::vector<std::string> decode(Framing framing, const std::string& bytes, std::size_t step) {
    FrameDecoder decoder(framing);
    std::vector<std::string> bodies;
    for (std::size_t at = 0; at < bytes.size(); at += step) {
        decoder.feed(std::string_view{bytes}.substr(at, step));
        for (auto& body : drain(decoder)) {
            bodies.push_back(std::move(body));
        }
    }
    EXPECT_FALSE(decoder.has_partial());
    return bodies;
}

std::string message_containing(const std::function<void()>& action) {
    try {
        action();
    } catch (const ProtocolError& e) {
        return e.what();
    }
    ADD_FAILURE() << "expected a ProtocolError";
    return {};
}

// ---- Content-Length --------------------------------------------------------

TEST(EngineFraming, ContentLengthDecodesAtEveryReadBoundary) {
    // Two frames, one with an astral character: Content-Length counts bytes.
    const std::string first = R"({"a":"😀"})";
    const std::string second = R"({"b":2})";
    const std::string wire = encode_frame(Framing::content_length, first) +
                             encode_frame(Framing::content_length, second);
    for (std::size_t step = 1; step <= wire.size(); ++step) {
        EXPECT_EQ(decode(Framing::content_length, wire, step),
                  (std::vector<std::string>{first, second}))
            << "step " << step;
    }
}

TEST(EngineFraming, HeaderNamesAreCaseInsensitiveAndOthersIgnored) {
    const std::string wire = "content-length: 2\r\n\r\n{}"
                             "CONTENT-LENGTH:2\r\n\r\n[]"
                             "Content-Type: application/vscode-jsonrpc; charset=utf-8\r\n"
                             "Content-Length:   3  \r\n\r\n123";
    EXPECT_EQ(decode(Framing::content_length, wire, wire.size()),
              (std::vector<std::string>{"{}", "[]", "123"}));
}

TEST(EngineFraming, AZeroLengthBodyIsAFrame) {
    EXPECT_EQ(decode(Framing::content_length, "Content-Length: 0\r\n\r\n", 5),
              (std::vector<std::string>{""}));
}

TEST(EngineFraming, PartialFrameIsReportedUntilComplete) {
    FrameDecoder decoder(Framing::content_length);
    decoder.feed("Content-Length: 4\r\n\r\n{}");
    EXPECT_FALSE(decoder.next().has_value());
    EXPECT_TRUE(decoder.has_partial());
    decoder.feed("[]");
    EXPECT_EQ(decoder.next(), std::optional<std::string>{"{}[]"});
    EXPECT_FALSE(decoder.has_partial());
}

TEST(EngineFraming, MalformedHeadersAreProtocolErrors) {
    const std::vector<std::string> bad = {
        "Content-Type: x\r\n\r\n{}",                        // no Content-Length
        "Content-Length: abc\r\n\r\n{}",                    // not a number
        "Content-Length: -2\r\n\r\n{}",                     // negative
        "Content-Length: 2x\r\n\r\n{}",                     // trailing junk
        "Content-Length:\r\n\r\n{}",                        // empty
        "garbage\r\n\r\n{}",                                // no colon
        "Content-Length: 2\r\nContent-Length: 3\r\n\r\n{}", // disagreeing
    };
    for (const std::string& wire : bad) {
        FrameDecoder decoder(Framing::content_length);
        decoder.feed(wire);
        EXPECT_THROW((void)decoder.next(), ProtocolError) << wire;
    }
}

TEST(EngineFraming, OversizeFrameNamesTheCap) {
    FrameDecoder decoder(Framing::content_length, 100);
    decoder.feed("Content-Length: 101\r\n\r\n");
    const std::string message = message_containing([&] { (void)decoder.next(); });
    EXPECT_NE(message.find("101"), std::string::npos) << message;
    EXPECT_NE(message.find("cap of 100 bytes"), std::string::npos) << message;
}

TEST(EngineFraming, AnUnterminatedHeaderBlockHitsItsCap) {
    FrameDecoder decoder(Framing::content_length);
    decoder.feed(std::string(FrameDecoder::max_header_bytes + 1, 'x'));
    EXPECT_THROW((void)decoder.next(), ProtocolError);
}

// ---- newline (MCP stdio) -----------------------------------------------------

TEST(EngineFraming, NewlineDecodesAtEveryReadBoundary) {
    const std::string wire = "{\"a\":\"é😀\"}\n{\"b\":2}\r\n\n  \n{}\n";
    for (std::size_t step = 1; step <= wire.size(); ++step) {
        EXPECT_EQ(decode(Framing::newline, wire, step),
                  (std::vector<std::string>{"{\"a\":\"é😀\"}", "{\"b\":2}", "{}"}))
            << "step " << step;
    }
}

TEST(EngineFraming, NewlineHoldsAnUnfinishedLine) {
    FrameDecoder decoder(Framing::newline);
    decoder.feed("{\"a\":1}");
    EXPECT_FALSE(decoder.next().has_value());
    EXPECT_TRUE(decoder.has_partial());
    decoder.feed("\n");
    EXPECT_EQ(decoder.next(), std::optional<std::string>{"{\"a\":1}"});
}

// 60 MB in reads of 64 KiB would be 30 GB to search, on the thread that serves every session.
TEST(EngineFraming, ALongLineIsSearchedOnce) {
    FrameDecoder decoder(Framing::newline);
    const std::string read(1000, 'x');
    std::size_t size = 0;
    for (int i = 0; i < 100; ++i) {
        decoder.feed(read);
        size += read.size();
        EXPECT_FALSE(decoder.next().has_value());
        EXPECT_FALSE(decoder.next().has_value()) << "asked again, with nothing new";
    }
    decoder.feed("\nnext\n");
    EXPECT_EQ(decoder.next().value_or("").size(), size);
    EXPECT_EQ(decoder.next(), std::optional<std::string>{"next"});
    EXPECT_FALSE(decoder.next().has_value());
    EXPECT_LE(decoder.looked_at(), size + 6);
}

TEST(EngineFraming, OversizeLineNamesTheCap) {
    FrameDecoder decoder(Framing::newline, 8);
    decoder.feed("123456789");
    const std::string message = message_containing([&] { (void)decoder.next(); });
    EXPECT_NE(message.find("cap of 8 bytes"), std::string::npos) << message;
}

TEST(EngineFraming, EncodeRoundTripsAndRejectsEmbeddedNewlines) {
    EXPECT_EQ(encode_frame(Framing::content_length, "{}"), "Content-Length: 2\r\n\r\n{}");
    EXPECT_EQ(encode_frame(Framing::newline, "{}"), "{}\n");
    EXPECT_THROW((void)encode_frame(Framing::newline, "{\n}"), InvariantError);
}

} // namespace
