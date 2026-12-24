#include "engine/update/http_wire.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::update::decode_chunked;
using ulsp::update::encode_get;
using ulsp::update::head_end;
using ulsp::update::parse_head;
using ulsp::update::parse_url;
using ulsp::update::resolve_location;

TEST(EngineUpdateUrl, ParsesHttpsWithDefaultPortAndTarget) {
    const auto url = parse_url("https://api.github.com/repos/o/r/releases?per_page=100");
    ASSERT_TRUE(url);
    EXPECT_TRUE(url.value().tls);
    EXPECT_EQ(url.value().host, "api.github.com");
    EXPECT_EQ(url.value().port, 443);
    EXPECT_EQ(url.value().target, "/repos/o/r/releases?per_page=100");
    EXPECT_EQ(url.value().to_string(), "https://api.github.com/repos/o/r/releases?per_page=100");
}

TEST(EngineUpdateUrl, BareHostGetsRootTargetAndExplicitPortRoundTrips) {
    const auto url = parse_url("https://example.org:8443");
    ASSERT_TRUE(url);
    EXPECT_EQ(url.value().port, 8443);
    EXPECT_EQ(url.value().target, "/");
    EXPECT_EQ(url.value().to_string(), "https://example.org:8443/");
}

TEST(EngineUpdateUrl, PlainHttpOnlyToLoopback) {
    EXPECT_TRUE(parse_url("http://127.0.0.1:9000/x"));
    EXPECT_TRUE(parse_url("http://localhost/x"));
    EXPECT_TRUE(parse_url("http://[::1]:80/x"));
    const auto remote = parse_url("http://github.com/x");
    ASSERT_FALSE(remote);
    EXPECT_NE(std::string(remote.error().what()).find("loopback"), std::string::npos);
}

TEST(EngineUpdateUrl, RefusesBadShapes) {
    EXPECT_FALSE(parse_url("ftp://x/y"));
    EXPECT_FALSE(parse_url("https:///path"));
    EXPECT_FALSE(parse_url("https://user:pw@host/"));
    EXPECT_FALSE(parse_url("https://host:0/"));
    EXPECT_FALSE(parse_url("https://host:70000/"));
    EXPECT_FALSE(parse_url("https://host:12a/"));
    EXPECT_FALSE(parse_url("https://host/a b"));
    EXPECT_FALSE(parse_url("https://host/a\r\nInjected: 1"));
}

TEST(EngineUpdateUrl, ResolvesRelativeAndAbsoluteRedirects) {
    const auto base = parse_url("https://github.com/o/r/releases/download/v1/x");
    ASSERT_TRUE(base);
    const auto relative = resolve_location(base.value(), "/elsewhere?a=1");
    ASSERT_TRUE(relative);
    EXPECT_EQ(relative.value().to_string(), "https://github.com/elsewhere?a=1");
    const auto absolute =
        resolve_location(base.value(), "https://objects.githubusercontent.com/blob");
    ASSERT_TRUE(absolute);
    EXPECT_EQ(absolute.value().host, "objects.githubusercontent.com");
    // A redirect may not downgrade to plain http off loopback.
    EXPECT_FALSE(resolve_location(base.value(), "http://evil.example/x"));
    EXPECT_FALSE(resolve_location(base.value(), "//evil.example/x"));
    // Nor on it: whatever listens there is not who the certificate named.
    EXPECT_FALSE(resolve_location(base.value(), "http://127.0.0.1:9000/x"));
    const auto local = parse_url("http://127.0.0.1:9000/x");
    ASSERT_TRUE(local);
    EXPECT_TRUE(resolve_location(local.value(), "http://localhost:9001/y"));
}

TEST(EngineUpdateWire, EncodesAGetWithHostAndClose) {
    const auto url = parse_url("http://127.0.0.1:8080/a");
    ASSERT_TRUE(url);
    EXPECT_EQ(encode_get(url.value(), {{"User-Agent", "ulsp/1"}}),
              "GET /a HTTP/1.1\r\nHost: 127.0.0.1:8080\r\nConnection: close\r\n"
              "User-Agent: ulsp/1\r\n\r\n");
}

TEST(EngineUpdateWire, ParsesStatusAndCaseInsensitiveHeaders) {
    const auto head = parse_head("HTTP/1.1 302 Found\r\nLocation: /x\r\ncontent-length:  12 ");
    ASSERT_TRUE(head);
    EXPECT_EQ(head.value().status, 302);
    EXPECT_EQ(head.value().header("location"), "/x");
    EXPECT_EQ(head.value().header("Content-Length"), "12");
    EXPECT_FALSE(head.value().header("Transfer-Encoding"));
}

TEST(EngineUpdateWire, RefusesMalformedHeads) {
    EXPECT_FALSE(parse_head("SSH-2.0-OpenSSH"));
    EXPECT_FALSE(parse_head("HTTP/1.1 2x0 OK"));
    EXPECT_FALSE(parse_head("HTTP/1.1 200 OK\r\nno colon here"));
    EXPECT_FALSE(parse_head("HTTP/1.1 200 OK\r\n: empty name"));
}

TEST(EngineUpdateWire, FindsTheEndOfTheHead) {
    EXPECT_EQ(head_end("HTTP/1.1 200 OK\r\n\r\nbody"), 19U);
    EXPECT_FALSE(head_end("HTTP/1.1 200 OK\r\n"));
}

TEST(EngineUpdateWire, DecodesChunkedBodiesIncludingExtensionsAndTrailers) {
    const auto body = decode_chunked("4;ext=1\r\nWiki\r\n5\r\npedia\r\n0\r\nX-T: 1\r\n\r\n");
    ASSERT_TRUE(body);
    ASSERT_TRUE(body.value());
    EXPECT_EQ(*body.value(), "Wikipedia");
    const auto empty = decode_chunked("0\r\n\r\n");
    ASSERT_TRUE(empty && empty.value());
    EXPECT_EQ(*empty.value(), "");
}

TEST(EngineUpdateWire, IncompleteChunkedBodyAsksForMore) {
    for (const char* partial : {"", "4", "4\r\nWi", "4\r\nWiki\r\n", "4\r\nWiki\r\n0\r\n",
                                "4\r\nWiki\r\n0\r\nX-T: 1\r\n"}) {
        const auto body = decode_chunked(partial);
        ASSERT_TRUE(body) << partial;
        EXPECT_FALSE(body.value()) << partial;
    }
}

TEST(EngineUpdateWire, RefusesMalformedChunks) {
    EXPECT_FALSE(decode_chunked("zz\r\nab\r\n0\r\n\r\n"));
    EXPECT_FALSE(decode_chunked("2\r\nabXY0\r\n\r\n"));
    EXPECT_FALSE(decode_chunked("\r\n"));
}

} // namespace
