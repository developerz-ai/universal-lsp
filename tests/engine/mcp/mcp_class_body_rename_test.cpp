// Python: a class's body binds names for its own statements. A `lambda` and a comprehension in it
// mean the module's name, or Python's own; a default, a decorator and an annotation mean the
// class's.
#include "marked_rename.hpp"

namespace ulsp::test {
namespace {

const std::vector<MarkedRename>& cases() {
    static const std::vector<MarkedRename> kCases{
        {"OfTheClass", {{"a.py", R"(size = 1


def deco(x):
    return lambda f: f


class Box:
    <!size!> = 2
    area = <<size>> * 2
    one = lambda self: size
    two = [size for _ in "ab"]
    three = [
        size
        for _ in range(<<size>>)
        if size
    ]
    four = lambda self, n=<<size>>: (
        size + n
    )

    @deco(<<size>>)
    @deco(lambda: size)
    def go(
        self,
        n=<<size>>,
        m=lambda: size,
        k: "<<size>>" = 1,
    ) -> <<size>>:
        return size + self.<<size>>

    class Lid(deco(<<size>>)):
        high = size


print(size, Box.<<size>>, Box().<<size>>)
)"}}},
        {"OfTheModule", {{"a.py", R"(<!size!> = 1


class Box:
    area = <<size>>
    size = 2
    one = lambda self: <<size>>
    two = [
        <<size>>
        for _ in range(size)
    ]

    def go(self, n=size):
        return <<size>>


print(<<size>>, Box.size)
)"}}},
        // `id` in the comprehension is Python's own.
        {"WithTheNameOfABuiltin", {{"a.py", R"(class Box:
    <!id!> = 4
    all = [id(k) > 0 for k in "a"]
    one = property(lambda self: id(self))

    def go(self, n=<<id>>):
        return id(n)


print(Box.all, Box.<<id>>)
)"}}},
        {"GivenItsOwnValue",
         {{"lib.py", "<!DOMAIN!> = \"a\"\n"}, {"a.py", R"(from lib import <<DOMAIN>>


class Box:
    DOMAIN = <<DOMAIN>>
    area = DOMAIN


print(Box.DOMAIN)
)"}}},
        {"OfAClassInIt", {{"a.py", R"(class Lid:
    def open(self):
        return 1


class Box:
    class <!Lid!>:
        def open(self):
            return 2

    class Low(<<Lid>>):
        pass

    all = [Lid() for _ in "ab"]

    def go(self, n: <<Lid>>) -> <<Lid>>:
        return Lid()


print(Box.<<Lid>>, Lid)
)"}}},
    };
    return kCases;
}

class EngineMcpClassBodyRename : public MarkedRenames {};

TEST_P(EngineMcpClassBodyRename, WritesWhatTheBodySees) {
    writes_the_proven_and_asks_of_the_rest(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpClassBodyRename, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

class EngineMcpClassBodyDelete : public McpFixture {
protected:
    /// What deleting `Box.size` answers, where the class goes on with `text`.
    std::string deleted(const std::string& text) {
        spit(repo() / "a.py", kAbove + "    size = 2\n" + text);
        start();
        return call("edit_symbol", R"({"handle":"Box.size","op":"delete","apply":true})").text;
    }

    const std::string kAbove = "size = 1\n\n\nclass Box:\n    low = 3\n";
};

TEST_F(EngineMcpClassBodyDelete, WhatADefaultReadsStays) {
    const std::string text = "\n    def go(self, n=size):\n        return n\n";
    const auto done = deleted(text);
    EXPECT_FALSE(done.starts_with("status: applied\n")) << done;
    EXPECT_NE(done.find("a.py:8"), std::string::npos) << done;
    EXPECT_EQ(slurp(repo() / "a.py"), kAbove + "    size = 2\n" + text) << done;
}

TEST_F(EngineMcpClassBodyDelete, WhatNothingReadsGoes) {
    const std::string text = "    go = lambda self: size\n    all = [size for _ in \"ab\"]\n";
    const auto done = deleted(text);
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / "a.py"), kAbove + text) << done;
}

} // namespace
} // namespace ulsp::test
