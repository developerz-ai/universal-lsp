// What may be `[Shop.Audit]` is never said to be none: every short run of what opens and closes
// comments and strings is put where one may stand, and read from the front as C# reads it.
#include "index/attribute_names.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <string>
#include <string_view>

namespace {

using namespace ulsp;

/// The code of `text`: a comment and a blank are none, and a string is `"`.
std::string code_of(std::string_view text) {
    std::string out;
    while (!text.empty()) {
        std::size_t length = 1;
        if (text.starts_with("/*")) {
            const auto end = text.find("*/", 2);
            length = end == std::string_view::npos ? text.size() : end + 2;
        } else if (text.starts_with("//")) {
            length = std::min(text.find('\n'), text.size());
        } else if (text.starts_with('"')) { // it ends with its line at most
            const auto end = text.find_first_of("\"\n", 1);
            length = end == std::string_view::npos ? text.size() : end + 1;
            out.push_back('"');
        } else if (text.front() != '\n') {
            out.push_back(text.front());
        }
        text.remove_prefix(length);
    }
    return out;
}

/// Each run of up to `most` of the signs, after `so_far`.
void each_run(std::size_t most, const std::function<void(const std::string&)>& with,
              const std::string& so_far = {}) {
    with(so_far);
    for (const char sign : std::string_view{"/*\"\n"}) {
        if (most > 0) {
            each_run(most - 1, with, so_far + sign);
        }
    }
}

TEST(AttributeNames, NoneIsMissedWhateverStandsBetween) {
    int found = 0;
    each_run(2, [&](const std::string& front) {
        each_run(5, [&](const std::string& between) {
            for (const auto& text :
                 {front + "Shop." + between + "Audit", front + "Shop" + between + ".Audit"}) {
                if (code_of(text).find("Shop.Audit") != std::string::npos) {
                    ++found;
                    ASSERT_TRUE(indexer::behind_a_dot(text, "Shop", "Audit")) << text;
                }
            }
            const auto types = front + "Audit" + between + "<";
            if (code_of(types).find("Audit<") != std::string::npos) {
                ++found;
                ASSERT_TRUE(indexer::takes_types(types, "Audit")) << types;
            }
        });
    });
    EXPECT_GT(found, 500);
}

TEST(AttributeNames, ANameIsReadAsItIsWritten) {
    each_run(6, [](const std::string& between) {
        const auto text = "Shop." + between + "Audit";
        if (between.find('"') == std::string::npos) { // no name has a string in it
            ASSERT_EQ(indexer::attribute_name(text), code_of(text)) << text;
        }
    });
}

TEST(AttributeNames, WhatIsWrittenOtherwiseIsNotIt) {
    for (const auto* text : {"Shop + Audit", "Shop.Other", "Shop.Till.Audit", "Audit",
                             "Shop /* . */ Audit", "Shop. /* ours */ + Audit"}) {
        EXPECT_FALSE(indexer::behind_a_dot(text, "Shop", "Audit")) << text;
    }
    EXPECT_TRUE(indexer::behind_a_dot("A /* a */ . B . Audit", "A.B", "Audit"));
    EXPECT_FALSE(indexer::behind_a_dot("B . Audit", "A.B", "Audit"));
    EXPECT_FALSE(indexer::takes_types("Audit + 1 < 2", "Audit"));
    EXPECT_TRUE(indexer::takes_types("AuditAttribute <int>", "Audit"));
}

} // namespace
