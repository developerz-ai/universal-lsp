// Source that is in no index, for it is over the size limit or cannot be read: whether it is source
// the settings say as well as its name, and that it does not use a name is known of one that was
// read alone.
#include "name_uses_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>

namespace ulsp::test {
namespace {

using Paths = std::vector<std::string>;

class UnreadFiles : public NameUses {
protected:
    void SetUp() override {
        if (::geteuid() == 0) {
            GTEST_SKIP() << "root reads every file";
        }
    }

    void TearDown() override {
        for (const char* path : {"app/big", kShut, kRules, kScript, kPipfile, kBinding}) {
            std::error_code none;
            fs::permissions(repo() / path, fs::perms::owner_all, none);
        }
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_to_ask() override {
        for (const char* path : {kShut, kRules, kScript, kPipfile, kBinding}) {
            if (fs::exists(repo() / path)) {
                fs::permissions(repo() / path, fs::perms::none);
            }
        }
        return NameUses::index_to_ask();
    }

    static constexpr const char* kShut = "app/shut.custom";
    static constexpr const char* kRules = "app/gen/.gitignore";
    static constexpr const char* kScript = "bin/deploy";
    static constexpr const char* kPipfile = "Pipfile";
    static constexpr const char* kBinding = "tools/bind.py";

    /// `line`, and more after it than an index takes of one file.
    static std::string too_large(const std::string& line) {
        std::string out = line + "\n";
        while (out.size() <= std::size_t{4} << 20) {
            out += "row = [1, 'some text of a row that nothing asks for']\n";
        }
        return out;
    }

    static Paths paths(const std::vector<indexer::UnreadFile>& files) {
        Paths out;
        for (const auto& file : files) {
            out.push_back(file.path);
        }
        return out;
    }
};

// Its size could not be asked any more, and it was taken for a file that is gone.
TEST_F(UnreadFiles, OneTooLargeThatCannotBeReadAnyMoreMayUseEveryName) {
    load({{"app/till.py", "def total():\n    return 1\n\n\ndef other():\n    return 2\n"},
          {"app/big/uses.py", too_large("total()")}});
    const Paths big{"app/big/uses.py"};
    EXPECT_EQ(paths(scan("total").passed_over), big);
    EXPECT_EQ(paths(scan("other").passed_over), Paths{}) << "it was read, and has no such name";
    fs::permissions(repo() / "app/big", fs::perms::none);
    EXPECT_EQ(paths(scan("total").passed_over), big);
    EXPECT_EQ(paths(scan("other").passed_over), big) << "nobody knows";
    EXPECT_FALSE(scan("other").none());
    fs::permissions(repo() / "app/big", fs::perms::owner_all);
    fs::remove(repo() / "app/big/uses.py");
    EXPECT_EQ(paths(scan("total").passed_over), Paths{}) << "that one is gone";
}

// By the end of its name it was no source at all, and left out of both lists.
TEST_F(UnreadFiles, TheSettingsSayWhatIsSource) {
    load({{"ulsp.toml", "[languages]\n\"*.custom\" = \"python\"\n\"notes/*.py\" = \"markdown\"\n"},
          {"app/till.py", "def total():\n    return 1\n"},
          {"app/uses.custom", too_large("total()")},
          {"notes/uses.py", too_large("total()")},
          {kShut, "total()\n"}});
    ASSERT_NE(snap_->status().too_large, nullptr);
    EXPECT_EQ(paths(*snap_->status().too_large), Paths{"app/uses.custom"});
    ASSERT_NE(snap_->status().unreadable, nullptr);
    EXPECT_EQ(paths(*snap_->status().unreadable), Paths{"app/shut.custom"});
    const auto uses = scan("total");
    EXPECT_EQ(paths(uses.passed_over), Paths{"app/uses.custom"});
    EXPECT_EQ(paths(uses.unreadable), Paths{"app/shut.custom"});
}

// Its first line would say that it is Python, and nobody can read that: it was in no list, and
// `total` had "none found". Of a Pipfile the name says that it is none.
TEST_F(UnreadFiles, AScriptWithoutAnExtensionMayUseEveryName) {
    load({{"app/till.py", "def total():\n    return 1\n"},
          {kScript, "#!/usr/bin/env python3\nfrom app.till import total\n\ntotal()\n"},
          {kPipfile, "[packages]\n"}});
    ASSERT_NE(snap_->status().unreadable, nullptr);
    EXPECT_EQ(paths(*snap_->status().unreadable), Paths{kScript});
    EXPECT_EQ(paths(scan("total").unreadable), Paths{kScript});
    EXPECT_FALSE(scan("total").none());
}

// Python takes a function of C out of its library by the name alone, and one that is `static` is in
// none.
TEST_F(UnreadFiles, OneOfAnotherLanguageMayUseWhatCLinks) {
    load({{"till.c", "int till_open(void) { return 1; }\nstatic int own(void) { return 2; }\n"
                     "int go(void) { return own(); }\n"},
          {kScript, "#!/bin/sh\n"},
          {kBinding, "import ctypes\n\nctypes.CDLL(\"libtill.so\").till_open()\n"}});
    ASSERT_NE(snap_->status().unreadable, nullptr);
    EXPECT_EQ(paths(*snap_->status().unreadable), (Paths{kScript, kBinding}));
    EXPECT_EQ(paths(scan("till_open").unreadable), (Paths{kScript, kBinding}));
    EXPECT_EQ(paths(scan("own").unreadable), Paths{}) << "no other file can name it";
}

// `!keep.gen.py` was not read, so the file it brings back was not in the index, and `total` had
// "none found".
TEST_F(UnreadFiles, WhereTheRulesOfADirectoryCannotBeReadItMayUseEveryName) {
    load({{".gitignore", "*.gen.py\n"},
          {kRules, "!keep.gen.py\n"},
          {"app/gen/keep.gen.py", "from app.till import total\n\ntotal()\n"},
          {"app/till.py", "def total():\n    return 1\n"}});
    EXPECT_FALSE(snap_->file_index("app/gen/keep.gen.py").has_value());
    ASSERT_NE(snap_->status().unreadable, nullptr);
    EXPECT_EQ(paths(*snap_->status().unreadable), Paths{"app/gen/"});
    EXPECT_EQ(paths(scan("total").unreadable), Paths{"app/gen/"});
}

} // namespace
} // namespace ulsp::test

#endif
