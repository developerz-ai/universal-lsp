// What a session is told while the index of its folder lacks files: never that nothing is
// there, never a list that looks complete (docs/engine/lsp.md, "While the index is not
// complete"). Every method of lsp/method_reads.hpp is asked, so a new one says what its
// answer claims. The slots of the background are held: the backlog stays for the test.
#include "lsp/method_reads.hpp"
#include "lsp_fixture.hpp"

#include <vector>

namespace ulsp::test {
namespace {

using lsp::detail::Claims;

constexpr std::int64_t content_modified = -32801;
constexpr std::int64_t request_failed = -32803;

class LspUnfinished : public LspFixture {
protected:
    /// The repository's index has published its first snapshot, with nothing in it.
    void start_unfinished() {
        integrate_all_below_ = 0; // any backlog is bulk work
        on_load_ = [this] {
            while (auto slot = registry_->options().host.slots->try_take()) {
                held_.push_back(std::move(*slot));
            }
        };
        start();
        open(uri(document_), text_);
        while (!pending()) {
        }
    }

    bool pending() {
        const auto folders = request("ulsp/status", "{}").result().require("folders").elements();
        const auto count = folders[0].field("pending");
        return count.present() && count.as_int() > 0;
    }

    void finish() {
        held_.clear();
        settle_index();
    }

    /// Parameters for any method: a place in the document, a query, an item of a hierarchy.
    std::string params(std::uint32_t line, std::uint32_t character) const {
        const std::string doc = uri(document_);
        const std::string folder = lsp::path_to_uri(fs::canonical(repo()));
        return R"({"textDocument":{"uri":")" + doc + R"("},"position":)" +
               position(line, character) + R"(,"query":"parseConfig","symbol":"parseConfig",)" +
               R"("newName":"other","context":{"includeDeclaration":true},)" +
               R"("range":{"start":)" + position(0, 0) + R"(,"end":)" + position(3, 0) + "}," +
               R"("positions":[)" + position(line, character) + R"(],"previousResultId":"1",)" +
               R"("files":[{"oldUri":")" + doc + R"(","newUri":")" + uri("src/later.ts") +
               R"("}],)" + R"("timeoutMs":0,"item":{"name":"parseConfig","kind":12,"uri":")" + doc +
               R"(","data":{"folder":")" + folder +
               R"(","path":"src/config.ts","qualifiedName":"parseConfig"}}})";
    }

    const std::string document_ = "src/late.ts";
    const std::string text_ = "export function late(): void {\n"
                              "  const own = 1;\n"
                              "  missing(own);\n"
                              "}\n";
    std::vector<session::IndexSlots::Slot> held_;
};

TEST_F(LspUnfinished, NoMethodAnswersAsIfTheIndexHadEverything) {
    start_unfinished();
    for (const auto& row : lsp::detail::method_reads) {
        const std::string method(row.method);
        // `missing`: nothing the document knows.
        const Reply r = request(method, params(2, method == "textDocument/signatureHelp" ? 10 : 4));
        switch (row.claims) {
        case Claims::nothing:
            EXPECT_EQ(r.message().find("not complete"), std::string::npos) << method;
            break;
        case Claims::what_it_finds:
        case Claims::what_it_finds_of_a_name:
            if (method == "textDocument/completion") {
                EXPECT_TRUE(r.result().require("isIncomplete").as_bool()) << method;
                break;
            }
            EXPECT_EQ(r.error(), content_modified) << method << ": " << r.message();
            EXPECT_NE(r.message().find("files not indexed yet"), std::string::npos) << r.message();
            break;
        case Claims::all_there_is:
            EXPECT_EQ(r.error(), request_failed) << method << ": " << r.message();
            EXPECT_NE(r.message().find("files not indexed yet"), std::string::npos) << r.message();
            break;
        }
    }
    const Reply lenses = request("textDocument/codeLens", params(0, 0));
    EXPECT_TRUE(lenses.result().elements().empty()) << "a count of what is indexed is too low";
    const Reply explored = request("ulsp/explore", params(0, 0));
    EXPECT_EQ(explored.result().require("status").as_string(), "partial");

    finish();
    for (const auto& row : lsp::detail::method_reads) {
        const Reply r = request(std::string(row.method), params(2, 4));
        EXPECT_EQ(r.message().find("not complete"), std::string::npos) << row.method;
    }
}

TEST_F(LspUnfinished, WhatTheDocumentAloneKnowsIsAnswered) {
    start_unfinished();
    const Reply uses = request("textDocument/references", params(1, 9));
    ASSERT_EQ(uses.error(), 0) << uses.message();
    EXPECT_EQ(uses.result().elements().size(), 2U);
    const Reply renamed = request("textDocument/rename", params(1, 9));
    EXPECT_EQ(renamed.error(), 0) << renamed.message();
    const Reply place = request("textDocument/definition", params(2, 11));
    ASSERT_EQ(place.error(), 0) << place.message();
    EXPECT_FALSE(place.result().elements().empty());
    finish();
}

// The cursor rests on a blank or a bracket most of the time, and editors ask there too.
TEST_F(LspUnfinished, WhereNoNameIsNothingIsTheWholeAnswer) {
    start_unfinished();
    for (const auto& row : lsp::detail::method_reads) {
        if (row.claims != Claims::what_it_finds_of_a_name) {
            continue;
        }
        for (const auto& [line, character] : {std::pair{1U, 0U}, {3U, 1U}, {99U, 0U}}) {
            const Reply r = request(std::string(row.method), params(line, character));
            EXPECT_EQ(r.error(), 0) << row.method << ": " << r.message();
            EXPECT_TRUE(r.result().is_null()) << row.method << " at " << line << ":" << character;
        }
    }
    EXPECT_EQ(request("textDocument/references", params(1, 0)).error(), 0);
    finish();
}

// A save is a backlog too, of a file or two: it is taken in, not reported.
TEST_F(LspUnfinished, AFewChangedFilesAreIndexedForTheAnswer) {
    start();
    settle_index();
    spit(repo() / document_, text_);
    spit(repo() / "src/more.ts", "import { late } from \"./late\";\nlate();\n");
    looks_.fetch_add(1);
    open(uri(document_), text_);
    const Reply r = request("textDocument/references", params(0, 17));
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(r.result().elements().size(), 3U);
}

} // namespace
} // namespace ulsp::test
