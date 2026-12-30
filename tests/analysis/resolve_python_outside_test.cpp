// Python: what is reached through a module that is not in the workspace is not in it, whatever
// the file calls so itself; and a function that its scope assigns anew.
#include "edges_from.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::analysis::test::edges_from;
using Files = std::map<std::string, std::string>;

/// What `go` of a class Point calls, where the module has a Point with an `empty`.
std::string called(const std::string& imports, const std::string& body) {
    return edges_from({{"a.py", imports +
                                    "\nclass Point:\n    @classmethod\n"
                                    "    def empty(cls): ...\n    def go(self, x):\n"
                                    "        return " +
                                    body + "\n"}},
                      "Point.go");
}

TEST(PythonOutside, AClassOfAModuleThatIsNotHereIsNotTheFilesOwn) {
    for (const auto& [imports, body] : std::vector<std::pair<std::string, std::string>>{
             {"import lib", "lib.Point.empty()"},
             {"import lib.shape", "lib.shape.Point.empty()"},
             {"import lib\nimport lib.shape", "lib.shape.Point.empty()"},
             {"import lib as v", "v.sub.Point.empty()"},
             {"from lib import shape", "shape.Point.empty()"},
         }) {
        EXPECT_EQ(called(imports, body), "") << imports << "\n" << body;
    }
    EXPECT_EQ(called("import lib", "Point.empty()"), "a.py:Point.empty");
    EXPECT_EQ(called("import lib", "x.Point.empty()"), "a.py:Point.empty?")
        << "nothing says what x is";
}

// `json.JSONEncoder.default(self, o)` in the JSONEncoder of a file.
TEST(PythonOutside, ACallOfTheClassItExtendsIsNoCallOfItself) {
    EXPECT_EQ(edges_from({{"enc.py", "import json\nclass JSONEncoder(json.JSONEncoder):\n"
                                     "    def default(self, o):\n"
                                     "        return json.JSONEncoder.default(self, o)\n"}},
                         "JSONEncoder.default"),
              "");
}

TEST(PythonOutside, AModuleThatIsHereIsAsked) {
    const Files files{{"app/__init__.py", ""},
                      {"app/shape.py", "class Point:\n    @classmethod\n    def empty(cls): ...\n"},
                      {"app/a.py", "from app import shape\nclass Point:\n    @classmethod\n"
                                   "    def empty(cls): ...\n    def go(self):\n"
                                   "        return shape.Point.empty()\n"}};
    EXPECT_EQ(edges_from(files, "Point.go").find("app/a.py:Point.empty "), std::string::npos);
    EXPECT_NE(edges_from(files, "Point.go").find("app/shape.py:Point.empty"), std::string::npos);
}

// `try: from lib import Till`, `except ImportError: class Till: ..`: a member of the one that is
// here is a guess, and that however many classes have one of the name, which nobody lists.
TEST(PythonOutside, AMemberOfAClassThatMayBeTheLibrarysIsAGuess) {
    Files files{{"compat.py", "try:\n    from lib import Till\nexcept ImportError:\n"
                              "    class Till:\n        name = ''\n"
                              "        def shut(self): ...\n"
                              "        def go(self):\n            return self.name\n"},
                {"use.py", "from compat import Till\n\ndef read(t: Till):\n    return t.name\n\n"
                           "def call(t: Till):\n    t.shut()\n\ndef lacks(t: Till):\n"
                           "    t.lock()\n"}};
    for (int i = 0; i < 40; ++i) {
        files["other" + std::to_string(i) + ".py"] = "class Other" + std::to_string(i) +
                                                     ":\n    name = ''\n    def shut(self): ...\n" +
                                                     "    def lock(self): ...\n";
    }
    EXPECT_EQ(edges_from(files, "read", "reads"), "compat.py:Till.name?");
    EXPECT_EQ(edges_from(files, "call"), "compat.py:Till.shut?");
    EXPECT_EQ(edges_from(files, "lacks"), "") << "no class it may be has that";
}

// `def pick(row): ...`, and `if fast: pick = first` below it: either may run.
TEST(PythonReassigned, AFunctionThatABranchAssignsAnewIsAGuess) {
    const std::string head = "from operator import itemgetter\ndef load(rows, fast):\n"
                             "    def pick(row):\n        return row[0]\n";
    EXPECT_EQ(edges_from({{"a.py", head + "    if fast:\n        pick = itemgetter(1)\n"
                                          "    return pick(rows)\n"}},
                         "load"),
              "a.py:load.pick?");
    EXPECT_EQ(edges_from({{"a.py", head + "    return pick(rows)\n"}}, "load"), "a.py:load.pick");
}

} // namespace
