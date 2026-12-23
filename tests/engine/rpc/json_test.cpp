#include "engine/core/error.hpp"
#include "engine/rpc/json.hpp"
#include "engine/rpc/session.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

using ulsp::core::ProtocolError;
using ulsp::rpc::JsonDoc;
using ulsp::rpc::JsonValue;
using ulsp::rpc::MutDoc;

static_assert(!std::is_constructible_v<JsonValue, yyjson_val*, std::string,
                                       std::shared_ptr<const ulsp::rpc::detail::JsonState>>);

std::string error_of(const std::function<void()>& action) {
    try {
        action();
    } catch (const ProtocolError& e) {
        return e.what();
    }
    ADD_FAILURE() << "expected a ProtocolError";
    return {};
}

TEST(EngineJson, ReadsTypedFields) {
    const JsonDoc doc =
        JsonDoc::parse(R"({"s":"héllo","b":true,"i":-3,"u":4294967295,"a":[1,2],"o":{"x":null}})");
    const JsonValue root = doc.root();
    EXPECT_EQ(root.require("s").as_string(), "héllo");
    EXPECT_TRUE(root.require("b").as_bool());
    EXPECT_EQ(root.require("i").as_int(), -3);
    EXPECT_EQ(root.require("u").as_uint32(), 4294967295U);
    EXPECT_EQ(root.require("a").elements().size(), 2U);
    EXPECT_TRUE(root.require("o").require("x").is_null());
    EXPECT_FALSE(root.field("missing").present());
    // Chaining through absent and null stays absent, so optional paths read cleanly.
    EXPECT_FALSE(root.field("missing").field("deeper").present());
    EXPECT_FALSE(root.require("o").field("x").field("y").present());
}

TEST(EngineJson, ElementsOutliveTheDocumentTheyCameFrom) {
    std::vector<JsonValue> elements;
    {
        const JsonDoc doc = JsonDoc::parse(R"([{"name":"alpha"},{"name":"beta"}])");
        elements = doc.root().elements();
    } // doc's arena is gone, but every value still holds it alive
    ASSERT_EQ(elements.size(), 2U);
    for (std::size_t i = 0; i < elements.size(); ++i) {
        EXPECT_EQ(elements[i].require("name").as_string(), i == 0 ? "alpha" : "beta")
            << elements[i].path();
    }
    const JsonValue name = elements[0].require("name");
    elements.clear();
    EXPECT_EQ(name.as_string(), "alpha");
}

TEST(EngineJson, MovedValuesBecomeAbsent) {
    JsonValue source = JsonDoc::parse("1").root();
    {
        JsonValue destination(std::move(source));
        EXPECT_EQ(destination.as_int(), 1);
    }
    EXPECT_FALSE(source.present());

    source = JsonDoc::parse("2").root();
    {
        JsonValue destination;
        destination = std::move(source);
        EXPECT_EQ(destination.as_int(), 2);
    }
    EXPECT_FALSE(source.present());
}

TEST(EngineJson, MovedDocumentHasAbsentRoot) {
    JsonDoc source = JsonDoc::parse("1");
    JsonDoc destination = std::move(source);
    EXPECT_EQ(destination.root().as_int(), 1);
    EXPECT_FALSE(source.root().present());
    EXPECT_EQ(source.root().path(), "$");
}

TEST(EngineJson, MismatchesNameThePathAndBothTypes) {
    const JsonDoc doc = JsonDoc::parse(R"({"params":{"textDocument":{"uri":5},"n":-1}})");
    const JsonValue params = doc.root().require("params");
    const std::string wrong_type =
        error_of([&] { (void)params.require("textDocument").require("uri").as_string(); });
    EXPECT_NE(wrong_type.find("$.params.textDocument.uri: expected string, got number"),
              std::string::npos)
        << wrong_type;
    const std::string missing = error_of([&] { (void)params.require("absent"); });
    EXPECT_NE(missing.find("$.params.absent: required field is missing"), std::string::npos);
    const std::string negative = error_of([&] { (void)params.require("n").as_uint32(); });
    EXPECT_NE(negative.find("non-negative 32-bit integer"), std::string::npos);
    EXPECT_THROW((void)params.require("n").field("x"), ProtocolError);
    EXPECT_THROW((void)params.elements(), ProtocolError);
}

TEST(EngineJson, IntegerRangesAreEnforced) {
    const JsonDoc doc = JsonDoc::parse(R"({"big":18446744073709551615,"over":4294967296,"f":1.5})");
    EXPECT_THROW((void)doc.root().require("big").as_int(), ProtocolError);
    EXPECT_THROW((void)doc.root().require("over").as_uint32(), ProtocolError);
    EXPECT_THROW((void)doc.root().require("f").as_int(), ProtocolError);
}

TEST(EngineJson, InvalidJsonNamesTheBytePosition) {
    const std::string message = error_of([] { (void)JsonDoc::parse(R"({"a":1,})"); });
    EXPECT_NE(message.find("invalid JSON at byte"), std::string::npos) << message;
    EXPECT_THROW((void)JsonDoc::parse(""), ProtocolError);
    EXPECT_THROW((void)JsonDoc::parse("{\"a\":\"\xff\"}"), ProtocolError); // invalid UTF-8
}

TEST(EngineJson, LargeMessagesOutgrowTheInlineArena) {
    std::string big = R"({"items":[)";
    for (int i = 0; i < 5000; ++i) {
        big += (i == 0 ? "" : ",") + std::string(R"({"k":"value-)") + std::to_string(i) + "\"}";
    }
    big += "]}";
    const JsonDoc doc = JsonDoc::parse(big);
    const auto items = doc.root().require("items").elements();
    ASSERT_EQ(items.size(), 5000U);
    EXPECT_EQ(items[4999].require("k").as_string(), "value-4999");

    MutDoc out;
    ulsp::rpc::MutVal copy = out.copy(doc.root());
    EXPECT_EQ(out.write(copy), big);
}

TEST(EngineJson, ADefaultStringViewIsAnEmptyString) {
    MutDoc out;
    const auto root = out.object();
    out.set(root, "none", out.string(std::string_view()));
    EXPECT_EQ(out.write(root), R"({"none":""})");
}

// What JSON cannot hold is repaired, never a reason to give no answer: a file name in
// Latin-1, an argument typed in another encoding.
TEST(EngineJson, TextThatIsNotUtf8IsWrittenAllTheSame) {
    MutDoc out;
    const auto list = out.array();
    out.push(list, out.string("caf\xe9"));
    out.push(list, out.path(std::filesystem::path(u8"caf\u00e9")));
    EXPECT_EQ(out.write(list), "[\"caf\xef\xbf\xbd\",\"caf\xc3\xa9\"]");
}

TEST(EngineJson, MutDocBuildsCompactJson) {
    MutDoc out;
    ulsp::rpc::MutVal root = out.object();
    out.set(root, "text", out.string("line\nnext \"q\" 😀"));
    out.set(root, "n", out.integer(-7));
    out.set(root, "ok", out.boolean(true));
    out.set(root, "none", out.null());
    ulsp::rpc::MutVal list = out.array();
    out.push(list, out.integer(1));
    out.set(root, "list", list);
    EXPECT_EQ(out.write(root),
              R"({"text":"line\nnext \"q\" 😀","n":-7,"ok":true,"none":null,"list":[1]})");
}

TEST(EngineJson, McpVersionNegotiationEchoesKnownAndFallsBackToNewest) {
    using ulsp::rpc::negotiate_mcp_version;
    EXPECT_EQ(negotiate_mcp_version("2025-06-18"), "2025-06-18");
    EXPECT_EQ(negotiate_mcp_version("2025-03-26"), "2025-03-26");
    EXPECT_EQ(negotiate_mcp_version("2025-11-25"), "2025-11-25");
    EXPECT_EQ(negotiate_mcp_version("2024-11-05"), "2025-11-25");
    EXPECT_EQ(negotiate_mcp_version("garbage"), "2025-11-25");
}

// Paths are bytes, and source is in whatever encoding it was written in: an answer
// about a Latin-1 file is an answer, not an error.
TEST(EngineJson, TextThatIsNoUtf8IsWrittenWithReplacementCharacters) {
    MutDoc doc;
    const auto root = doc.object();
    doc.set(root, "caf\xe9",
            doc.string("a\xff\xe2\x82"
                       "b"));
    EXPECT_EQ(doc.write(root), "{\"caf\xef\xbf\xbd\":\"a\xef\xbf\xbd\xef\xbf\xbd"
                               "b\"}");
}

} // namespace
