// What reading documentation in XML costs as a comment grows, in steps (steps.hpp): in line with
// its length, whatever half a tag it is full of.
#include "analysis/extract/doc_text.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

// A tag that has no end has to be given up at the next `<`, not at the end of the text.
TEST(XmlDocSteps, GrowWithTheText) {
    for (const std::string_view piece : {"<a", "<b>", "<c x=\"", "&", "<![CDATA[", "</d", " \n"}) {
        const auto cost = [&](int n) {
            std::string raw = "/// <summary>";
            for (int i = 0; i < n; ++i) {
                raw += piece;
            }
            return ulsp::test::steps_of(
                [&] { static_cast<void>(ulsp::analysis::extract::doc_text(raw)); });
        };
        EXPECT_LE(ulsp::test::growth(cost, 500), ulsp::test::linear) << piece;
    }
}

} // namespace
