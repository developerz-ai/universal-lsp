// workspace/willRenameFiles: the edits an editor makes before it moves a file or a folder, of the
// texts it has open, at positions it counts in UTF-16.
#include "lsp_navigation_fixture.hpp"

#include <gtest/gtest.h>
#include <yyjson.h>

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using namespace ulsp;
using namespace ulsp::test;

class LspFileRename : public LspNavigation {
protected:
    Reply will_rename(const std::vector<std::pair<std::string, std::string>>& moves) {
        std::string files;
        for (const auto& [from, to] : moves) {
            files += (files.empty() ? "" : ",") + std::string(R"({"oldUri":")") + uri(from) +
                     R"(","newUri":")" + uri(to) + R"("})";
        }
        return request("workspace/willRenameFiles", R"({"files":[)" + files + "]}");
    }

    /// `line:from-to text` of each edit, by file; `line:from-line:to` of one that crosses lines.
    std::map<std::string, std::vector<std::string>> edits(const Reply& r) const {
        std::map<std::string, std::vector<std::string>> out;
        const auto changes = r.result().require("changes");
        yyjson_obj_iter each = yyjson_obj_iter_with(changes.raw());
        for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&each)) != nullptr;) {
            const std::string_view at(yyjson_get_str(key), yyjson_get_len(key));
            const auto file = relative(at);
            for (const auto& edit : changes.require(at).elements()) {
                const auto range = edit.require("range");
                const auto begin = range.require("start");
                const auto end = range.require("end");
                out[file].push_back(std::to_string(begin.require("line").as_int()) + ":" +
                                    std::to_string(begin.require("character").as_int()) + "-" +
                                    (begin.require("line").as_int() == end.require("line").as_int()
                                         ? ""
                                         : std::to_string(end.require("line").as_int()) + ":") +
                                    std::to_string(end.require("character").as_int()) + " " +
                                    std::string(edit.require("newText").as_string()));
            }
        }
        return out;
    }

    /// A message to the person with `part` in it.
    static auto message_of(const std::string& part) {
        return [part](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            return method.present() && method.as_string() == "window/showMessage" &&
                   m.require("params").require("message").as_string().find(part) !=
                       std::string_view::npos;
        };
    }

    using Edits = std::map<std::string, std::vector<std::string>>;
};

TEST_F(LspFileRename, WhoImportsTheFileAndWhatItImports) {
    const auto r = will_rename({{"src/log.ts", "src/lib/log.ts"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(edits(r), (Edits{{"src/main.ts", {"1:21-26 ./lib/log"}},
                               {"src/log.ts", {"0:22-28 ../main"}}})); // the path it has yet
}

// The index has another text of it, and no import there.
TEST_F(LspFileRename, ATextThatIsNotSaved) {
    const auto config = uri("src/config.ts");
    open(config, "/* \xF0\x9F\x98\x80 */ import { log } from './log';\n", "typescript");
    const auto r = will_rename({{"src/log.ts", "src/lib/log.ts"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    // The face is two units of UTF-16, and four bytes.
    EXPECT_EQ(edits(r)["src/config.ts"], (std::vector<std::string>{"0:30-35 ./lib/log"}));
}

TEST_F(LspFileRename, AFolder) {
    const auto r = will_rename({{"src", "lib"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(edits(r), (Edits{{"test/config.test.ts", {"0:29-42 ../lib/config"}}}));
}

TEST_F(LspFileRename, TwoFilesAtOnce) {
    const auto r =
        will_rename({{"src/log.ts", "src/lib/log.ts"}, {"src/main.ts", "src/lib/main.ts"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    // They go together: what they import of each other stays.
    EXPECT_EQ(edits(r), (Edits{{"src/main.ts", {"0:29-37 ../config"}}}));
}

TEST_F(LspFileRename, NothingToDoIsNull) {
    EXPECT_TRUE(will_rename({{"src/main.ts", "src/main.ts"}}).result().is_null());
    EXPECT_TRUE(will_rename({{"README.md", "docs/README.md"}}).result().is_null());
}

// The editor moves it whatever is answered: a person has to hear that nothing follows.
TEST_F(LspFileRename, WhatCannotBeFollowedIsSaid) {
    const auto r = will_rename({{"go/main.go", "cmd/main.go"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().is_null());
    const auto said = log_.wait(
        [](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            return method.present() && method.as_string() == "window/showMessage";
        },
        "a message");
    EXPECT_NE(said.find("go/main.go cannot be moved by its imports alone"), std::string::npos)
        << said;
}

TEST_F(LspFileRename, AnImportThatIsWrittenAlreadyIsSaid) {
    open(uri("src/config.ts"), "import { log } from './lib/log';\n", "typescript");
    const auto r = will_rename({{"src/log.ts", "src/lib/log.ts"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_FALSE(edits(r).contains("src/config.ts"));
    const auto said = log_.wait(
        [](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            return method.present() && method.as_string() == "window/showMessage";
        },
        "a message");
    EXPECT_NE(said.find("1 import that led nowhere will lead to the moved file: src/config.ts:1"),
              std::string::npos)
        << said;
}

class LspPathUserRename : public LspFileRename {
protected:
    void SetUp() override {
        spit(repo() / "Procfile", "web: node ./src/log.ts\n");
        LspFileRename::SetUp();
    }
};

TEST_F(LspPathUserRename, OpenPathUserHasExactRange) {
    const auto path = uri("Procfile");
    const auto source = slurp(repo() / "src/log.ts");
    open(path, "# draft\nweb: node ./src/log.ts # keep this\n", "plaintext");
    const auto result = will_rename({{"src/log.ts", "src/lib/log.ts"}});
    ASSERT_EQ(result.error(), 0) << result.message();
    ASSERT_EQ(result.result().require("changes").require(path).elements().size(), 1U);
    EXPECT_EQ(edits(result)["Procfile"], (std::vector<std::string>{"1:10-22 ./src/lib/log.ts"}));
    EXPECT_EQ(slurp(repo() / "Procfile"), "web: node ./src/log.ts\n");
    EXPECT_EQ(slurp(repo() / "src/log.ts"), source);
    EXPECT_FALSE(fs::exists(repo() / "src/lib/log.ts"));
}

TEST_F(LspPathUserRename, UnsupportedPathUserLeavesNoEdit) {
    const auto source = slurp(repo() / "src/log.ts");
    open(uri("Procfile"), "web: node ./src/log.ts && echo done\n", "plaintext");
    const auto result = will_rename({{"src/log.ts", "src/lib/log.ts"}});
    ASSERT_EQ(result.error(), 0) << result.message();
    EXPECT_TRUE(result.result().is_null());
    log_.wait(
        [&](const rpc::JsonValue& m) {
            return message_of("Procfile:1")(m) && m.require("params").require("type").as_int() == 2;
        },
        "located path-user warning");
    EXPECT_EQ(slurp(repo() / "Procfile"), "web: node ./src/log.ts\n");
    EXPECT_EQ(slurp(repo() / "src/log.ts"), source);
    EXPECT_FALSE(fs::exists(repo() / "src/lib/log.ts"));
}

class LspScriptRename : public LspFileRename {
protected:
    void SetUp() override {
        spit(repo() / "src/till.js", "export const till = 1;\n");
        spit(repo() / "src/till.d.ts", "export const till: number;\n");
        for (const std::string name : {"desk.js", "typed.ts"}) {
            spit(repo() / "src" / name, "import { till } from './till.js';\n");
        }
        LspFileRename::SetUp();
    }
};

// Node runs the script, and its importer goes with that. TypeScript reads the declarations, which
// the editor leaves where they are.
TEST_F(LspScriptRename, WithoutItsDeclarations) {
    const std::vector<std::string> moved{"0:22-31 ./lib/till.js"};
    const auto alone = will_rename({{"src/till.js", "src/lib/till.js"}});
    ASSERT_EQ(alone.error(), 0) << alone.message();
    EXPECT_EQ(edits(alone), (Edits{{"src/desk.js", moved}}));
    // Said before the answer.
    EXPECT_TRUE(log_.has(
        message_of("src/till.d.ts has the declarations of src/till.js, and stays: move it too")));
    EXPECT_TRUE(
        log_.has(message_of("1 import cannot be followed to where the file goes: src/typed.ts:1")));

    const auto said = log_.count(message_of(""));
    const auto both =
        will_rename({{"src/till.js", "src/lib/till.js"}, {"src/till.d.ts", "src/lib/till.d.ts"}});
    ASSERT_EQ(both.error(), 0) << both.message();
    EXPECT_EQ(edits(both), (Edits{{"src/desk.js", moved}, {"src/typed.ts", moved}}));
    EXPECT_EQ(log_.count(message_of("")), said);
}

// `code src/draft.ts` of a file that is not there yet.
TEST_F(LspFileRename, ADocumentThatWasNeverSaved) {
    open(uri("src/draft.ts"), "import { log } from './log';\nimport { late } from '@/log';\n",
         "typescript");
    const auto r = will_rename({{"src/log.ts", "src/lib/log.ts"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(edits(r)["src/draft.ts"], (std::vector<std::string>{"0:21-26 ./lib/log"}));
    EXPECT_TRUE(
        log_.has(message_of("1 import cannot be followed to where the file goes: src/draft.ts:2")));
}

// Nothing follows its imports, and its package is where it stands: that is said, as of a file that
// is saved.
TEST_F(LspFileRename, ADocumentThatWasNeverSavedAndIsOfItsPlace) {
    open(uri("shop/draft.go"), "package shop\n", "go");
    const auto r = will_rename({{"shop/draft.go", "desk/draft.go"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(log_.has(message_of("shop/draft.go cannot be moved by its imports alone: in go the "
                                    "directory is the package")));
}

#if !defined(_WIN32)
class LspLinkRename : public LspFileRename {
protected:
    void SetUp() override {
        spit(repo() / "src/linked.ts", "import { log } from './alias';\n");
        fs::create_symlink("log.ts", repo() / "src/alias.ts");
        LspFileRename::SetUp();
    }
};

// The editor moves the link: src/log.ts stays, and who imports it by its own name.
TEST_F(LspLinkRename, IsOfTheLinkAndNotOfItsFile) {
    const auto r = will_rename({{"src/alias.ts", "src/other.ts"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(edits(r), (Edits{{"src/linked.ts", {"0:21-28 ./other"}}}));
}
#endif

// Several files that an editor moves at once, which one statement takes.
class LspStatementRename : public LspFileRename {
protected:
    void SetUp() override {
        for (const std::string name : {"__init__", "lamp", "till", "bell"}) {
            spit(repo() / "shop" / (name + ".py"), "");
        }
        spit(repo() / "some.py", "from shop import (lamp,\n                  till,\n"
                                 "                  bell)\n");
        spit(repo() / "all.py", "from shop import till, bell\n");
        LspFileRename::SetUp();
    }
};

TEST_F(LspStatementRename, IsWrittenForEach) {
    const auto r =
        will_rename({{"shop/till.py", "shop/core/till.py"}, {"shop/bell.py", "shop/desk/bell.py"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_EQ(edits(r),
              (Edits{{"some.py",
                      {"0:22-2:23 ,\n)\nfrom shop.core import till\nfrom shop.desk import bell"}},
                     {"all.py", {"0:5-23 shop.core import till\nfrom shop.desk import "}}}));
}

// An alias that nothing here knows, and what the moved file says of its place.
TEST_F(LspFileRename, WhatMayBeOfItIsSaid) {
    open(uri("src/config.ts"), "import { log } from '@/log';\n", "typescript");
    open(uri("src/log.ts"), "import { main } from './main';\nvi.mock('./main');\n", "typescript");
    const auto r = will_rename({{"src/log.ts", "lib/log.ts"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    for (const std::string part :
         {"1 import cannot be followed to where the file goes: src/config.ts:1",
          "1 path in what moves leads elsewhere from the new place: src/log.ts:2"}) {
        EXPECT_FALSE(log_.wait(message_of(part), part).empty());
    }
}

class LspUnreadRename : public LspFileRename {
protected:
    void SetUp() override {
        spit(repo() / "src/till.js", "export const till = 1;\n");
        // Git takes it for text, by its first 8,000 bytes, so it is in the index; and no parser
        // does.
        spit(repo() / "src/blob.js", "import { till } from './till.js';\n//" +
                                         std::string(8050, '-') + std::string(1, '\0'));
        LspFileRename::SetUp();
    }
};

TEST_F(LspUnreadRename, IsSaidWhereItsNameIsThere) {
    const auto r = will_rename({{"src/till.js", "src/lib/till.js"}});
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(log_.has(
        message_of("1 file was not read, and may import what moves: src/blob.js (binary)")));
}

TEST_F(LspFileRename, TheEditorIsToldWhichFilesToAskAbout) {
    const auto filters = init_.result()
                             .require("capabilities")
                             .require("workspace")
                             .require("fileOperations")
                             .require("willRename")
                             .require("filters")
                             .elements();
    ASSERT_EQ(filters.size(), 2U);
    const auto files = filters[0].require("pattern");
    EXPECT_EQ(files.require("matches").as_string(), "file");
    const std::string glob(files.require("glob").as_string());
    for (const char* ending : {"ts", "tsx", "js", "vue", "py", "hpp", "rb", "lua", "scss", "go"}) {
        EXPECT_TRUE(glob.find("{" + std::string(ending) + ",") != std::string::npos ||
                    glob.find("," + std::string(ending) + ",") != std::string::npos ||
                    glob.find("," + std::string(ending) + "}") != std::string::npos)
            << ending << " in " << glob;
    }
    EXPECT_EQ(glob.find(",sql"), std::string::npos) << glob;
    EXPECT_EQ(filters[1].require("pattern").require("matches").as_string(), "folder");
}

} // namespace
