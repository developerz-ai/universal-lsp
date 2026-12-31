#include "engine/core/error.hpp"
#include "engine/lsp/uri.hpp"

#include <gtest/gtest.h>

namespace {

using ulsp::lsp::path_to_uri;
using ulsp::lsp::uri_to_path;

TEST(EngineLspUri, FileUrisDecodeToPaths) {
    EXPECT_EQ(uri_to_path("file:///w/a.ts"), std::filesystem::path("/w/a.ts"));
    EXPECT_EQ(uri_to_path("file:///a%20b/c%23d.ts"), std::filesystem::path("/a b/c#d.ts"));
    EXPECT_EQ(uri_to_path("FILE:///w/x"), std::filesystem::path("/w/x"));
    EXPECT_EQ(uri_to_path("file://localhost/w/x"), std::filesystem::path("/w/x"));
    // UTF-8 percent-encoded: é and 😀.
    EXPECT_EQ(uri_to_path("file:///w/%C3%A9%F0%9F%98%80.py"),
              std::filesystem::path("/w/\xC3\xA9\xF0\x9F\x98\x80.py"));
    // Query and fragment are not part of the path.
    EXPECT_EQ(uri_to_path("file:///w/a.ts?x=1#L3"), std::filesystem::path("/w/a.ts"));
}

TEST(EngineLspUri, OtherSchemesAndHostsAreNotLocalPaths) {
    EXPECT_FALSE(uri_to_path("untitled:Untitled-1").has_value());
    EXPECT_FALSE(uri_to_path("https://example.com/a.ts").has_value());
    EXPECT_FALSE(uri_to_path("file://server/share/a.ts").has_value());
    EXPECT_FALSE(uri_to_path("file:").has_value());
}

TEST(EngineLspUri, AMalformedEscapeIsTheClientsBug) {
    EXPECT_THROW((void)uri_to_path("file:///w/%G1"), ulsp::core::ProtocolError);
    EXPECT_THROW((void)uri_to_path("file:///w/%4"), ulsp::core::ProtocolError);
    EXPECT_THROW((void)uri_to_path("file:///w/%"), ulsp::core::ProtocolError);
}

// The disk reads a path to there: it would be another file.
TEST(EngineLspUri, AZeroByteIsTheClientsBugToo) {
    EXPECT_THROW((void)uri_to_path("file:///w/a.sh%00.ts"), ulsp::core::ProtocolError);
    EXPECT_EQ(uri_to_path("file:///w/a%0D"), std::filesystem::path("/w/a\r"));
}

TEST(EngineLspUri, PathsEncodeEverythingButUnreservedAndSlash) {
    EXPECT_EQ(path_to_uri("/w/a.ts"), "file:///w/a.ts");
    EXPECT_EQ(path_to_uri("/a b/c#d:e"), "file:///a%20b/c%23d%3Ae");
    EXPECT_EQ(path_to_uri("/w/\xC3\xA9.py"), "file:///w/%C3%A9.py");
    EXPECT_EQ(path_to_uri("/w/a-b_c.d~e"), "file:///w/a-b_c.d~e");
}

TEST(EngineLspUri, RoundTrip) {
    for (const char* path : {"/w/a.ts", "/a b/c#d", "/w/\xF0\x9F\x98\x80/x%y", "/w/[1]/(2)"}) {
        EXPECT_EQ(uri_to_path(path_to_uri(path)), std::filesystem::path(path)) << path;
    }
}

} // namespace
