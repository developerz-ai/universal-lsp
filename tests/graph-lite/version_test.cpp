// Nothing under tests/graph-lite/ may name a caller's domain concept. If a test
// here needs borrowed vocabulary to describe itself, the API leaked and the
// extraction just got more expensive. Guard: scripts/lint/graph-lite-vocabulary.ts
#include "graph-lite.h"

#include "graph-lite.hpp"

#include <gtest/gtest.h>

#include <climits>
#include <set>
#include <string>

extern "C" int graph_lite_c_abi_smoke(void);
extern "C" int graph_lite_c_abi_concurrency_smoke(void);

TEST(Version, LinkedLibraryMatchesHeader) {
    const auto v = graph_lite::version();
    EXPECT_EQ(v.major, GRAPH_LITE_VERSION_MAJOR);
    EXPECT_EQ(v.minor, GRAPH_LITE_VERSION_MINOR);
    EXPECT_EQ(v.patch, GRAPH_LITE_VERSION_PATCH);
}

TEST(Version, StringMatchesComponents) {
    EXPECT_STREQ(graph_lite::version_string(), GRAPH_LITE_VERSION_STRING);
}

TEST(Version, CompatibilityCheckAcceptsTheHeaderVersion) {
    EXPECT_EQ(graph_lite_check_version(GRAPH_LITE_VERSION_MAJOR, GRAPH_LITE_VERSION_MINOR,
                                       GRAPH_LITE_VERSION_PATCH),
              GRAPH_LITE_OK);
}

TEST(Version, CompatibilityCheckRejectsADifferentVersion) {
    EXPECT_EQ(graph_lite_check_version(GRAPH_LITE_VERSION_MAJOR, GRAPH_LITE_VERSION_MINOR,
                                       GRAPH_LITE_VERSION_PATCH + 1),
              GRAPH_LITE_ERR_VERSION_MISMATCH);
}

TEST(CAbi, HeaderCompilesAndLinksAsC) {
    // The assertions live in the .c file; a non-zero return names which one
    // failed. This test exists so the C translation unit is actually linked —
    // a file that compiles but is never linked proves nothing about the ABI.
    EXPECT_EQ(graph_lite_c_abi_smoke(), 0);
}

// Every snapshot, batch, filter and algorithm entry point once, from C.
TEST(CAbi, ConcurrencyAndAlgorithmSurfaceIsCallableFromC) {
    EXPECT_EQ(graph_lite_c_abi_concurrency_smoke(), 0);
}

TEST(CAbi, StatusStringIsNeverNull) {
    EXPECT_STREQ(graph_lite_status_string(GRAPH_LITE_OK), "ok");
    EXPECT_NE(graph_lite_status_string(static_cast<graph_lite_status>(9999)), nullptr);
}

TEST(CAbi, DefinedStatusesHaveDistinctMessages) {
    EXPECT_EQ(static_cast<int>(GRAPH_LITE_ERR_END), 8);
    EXPECT_EQ(static_cast<int>(GRAPH_LITE_ERR_NO_PATH), 9);
    EXPECT_STREQ(graph_lite_status_string(GRAPH_LITE_ERR_END), "end of iteration");
    EXPECT_STREQ(graph_lite_status_string(GRAPH_LITE_ERR_NO_PATH), "no path");
    EXPECT_EQ(static_cast<int>(GRAPH_LITE_ERR_UNSUPPORTED), 10);
    EXPECT_EQ(static_cast<int>(GRAPH_LITE_ERR_READ_ONLY), 11);
    EXPECT_STREQ(graph_lite_status_string(GRAPH_LITE_ERR_READ_ONLY), "read only");
    EXPECT_STREQ(graph_lite_status_string(GRAPH_LITE_ERR_UNSUPPORTED),
                 "unsupported on this platform");
    // A refused file version names the fix, not just the reason.
    EXPECT_NE(
        std::string(graph_lite_status_string(GRAPH_LITE_ERR_VERSION_MISMATCH)).find("re-create"),
        std::string::npos);

    // Every defined code has a distinct, non-empty, known message.
    std::set<std::string> seen;
    for (int code = 0; code <= static_cast<int>(GRAPH_LITE_ERR_READ_ONLY); ++code) {
        const char* text = graph_lite_status_string(static_cast<graph_lite_status>(code));
        ASSERT_NE(text, nullptr) << "code " << code;
        EXPECT_NE(std::string(text), "") << "code " << code;
        EXPECT_NE(std::string(text), "unknown status") << "code " << code;
        EXPECT_TRUE(seen.insert(text).second) << "duplicate message for code " << code;
    }
}

TEST(CAbi, UnknownStatusCodesGetTheSameNonNullString) {
    const std::string unknown = "unknown status";
    for (int code = -5; code <= 64; ++code) {
        const char* text = graph_lite_status_string(static_cast<graph_lite_status>(code));
        ASSERT_NE(text, nullptr) << "code " << code;
        if (code < 0 || code > static_cast<int>(GRAPH_LITE_ERR_READ_ONLY)) {
            EXPECT_EQ(std::string(text), unknown) << "code " << code;
        }
    }
    for (const int code : {INT_MAX, INT_MIN, INT_MIN + 1, -1}) {
        const char* text = graph_lite_status_string(static_cast<graph_lite_status>(code));
        ASSERT_NE(text, nullptr) << "code " << code;
        EXPECT_EQ(std::string(text), unknown) << "code " << code;
    }
}

TEST(CAbi, ErrorCarriesTheCodeNotJustAMessage) {
    // A binding that only gets a message cannot branch on the reason.
    try {
        graph_lite::check(GRAPH_LITE_ERR_NOT_FOUND);
        FAIL() << "check() must throw on a non-OK status";
    } catch (const graph_lite::Error& e) {
        EXPECT_EQ(e.status(), GRAPH_LITE_ERR_NOT_FOUND);
    }
}
