// `from app import lamp, till`, where one of the two moves: a statement for each module, in the
// order that Python ran the one, and the last item of a name still has it.
#include "moved_files.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <utility>

namespace {

using ulsp::test::MovedFiles;
using EngineMcpMoveSplit = ulsp::test::MovedFilesTest;

constexpr auto kTill = "def open():\n    return 1\n";

/// app/till.py goes to app/core/. The move back leaves two statements where one was.
MovedFiles split(const std::string& test, std::map<std::string, std::string> files,
                 std::map<std::string, std::string> after) {
    files.insert({{"app/__init__.py", "VERSION = 1\n"},
                  {"app/core/__init__.py", ""},
                  {"app/bell.py", kTill},
                  {"app/lamp.py", kTill},
                  {"app/till.py", kTill}});
    return {.test = test,
            .from = "app/till.py",
            .to = "app/core/till.py",
            .files = std::move(files),
            .after = std::move(after),
            .back = false};
}

const MovedFiles kCases[] = {
    split("TheOrderStays",
          {{"first.py", "from app import till, lamp\n"},
           {"last.py", "from app import lamp, till\n"},
           {"between.py", "from app import bell, till, lamp\n"},
           {"below.py", "from app import lamp, \\\n    till\n"}},
          {{"first.py", "from app.core import till\nfrom app import lamp\n"},
           {"last.py", "from app import lamp\nfrom app.core import till\n"},
           {"between.py", "from app import bell\nfrom app.core import till\n"
                          "from app import lamp\n"},
           {"below.py", "from app import lamp\nfrom app.core import till\n"}}),
    split("TheLastOfTwoWithOneNameHasIt",
          {{"a.py", "from app import till as x, lamp as x\nx.open()\n"},
           {"b.py", "from app import lamp as x, till as x\nx.open()\n"}},
          {{"a.py", "from app.core import till as x\nfrom app import lamp as x\nx.open()\n"},
           {"b.py", "from app import lamp as x\nfrom app.core import till as x\nx.open()\n"}}),
    // Behind a `;` a line break would end what stands before it, and a comment what is behind it.
    split("ALineThatHasMoreInIt",
          {{"a.py", "from app import lamp, till; lamp.open()\n"},
           {"b.py",
            "ready = 1\nif ready: from app import (lamp,\n    till, # note\n); lamp.open()\n"},
           {"c.py", "ready = 1; from app import till, lamp  # both\n"},
           {"d.py", "if True: \\\n    from app import till, lamp\n"}},
          {{"a.py", "from app import lamp; from app.core import till; lamp.open()\n"},
           {"b.py", "ready = 1\nif ready: from app import (lamp,\n); from app.core import (\n"
                    "    till, # note\n); lamp.open()\n"},
           {"c.py", "ready = 1; from app.core import till; from app import lamp  # both\n"},
           {"d.py", "if True: \\\n    from app.core import till; from app import lamp\n"}}),
    split("ABracketWithALineForEach",
          {{"a.py", "from app import (\n    lamp,\n    till,  # the desk\n)\n"},
           {"b.py", "from app import (\n    till,\n    lamp,\n)\n"},
           {"c.py", "def run():\n    from app import (\n        bell,\n        till,\n"
                    "        # the last\n        lamp,\n    )\n"},
           {"d.py", "from app import (  # all of it\r\n    till,\r\n    lamp,\r\n)\r\n"}},
          {{"a.py", "from app import (\n    lamp,\n)\nfrom app.core import till  # the desk\n"},
           {"b.py", "from app.core import till\nfrom app import (\n    lamp,\n)\n"},
           {"c.py", "def run():\n    from app import (\n        bell,\n    )\n"
                    "    from app.core import till\n    from app import (\n"
                    "        # the last\n        lamp,\n    )\n"},
           {"d.py", "from app.core import (  # all of it\r\n    till,\r\n)\r\n"
                    "from app import (\r\n    lamp,\r\n)\r\n"}}),
    split("SeveralNamesOfABracket",
          {{"a.py", "from app import (lamp,\n    till,\n    till as bell)\n"},
           {"b.py", "from app import (till,\n    till as bell,\n    lamp)\n"},
           {"c.py", "from app import (lamp, till,  # both\n    till as bell)\n"},
           {"d.py", "from app import (lamp\n    , till\n    , till as bell)\n"},
           {"e.py", "from app import(till, lamp)\n"}},
          {{"a.py", "from app import (lamp,\n)\nfrom app.core import (\n    till,\n"
                    "    till as bell)\n"},
           {"b.py", "from app.core import (till,\n    till as bell,\n)\nfrom app import (\n"
                    "    lamp)\n"},
           {"c.py", "from app import (lamp)\nfrom app.core import (till,  # both\n"
                    "    till as bell)\n"},
           {"d.py", "from app import (lamp\n)\nfrom app.core import (\n    till\n"
                    "    , till as bell)\n"},
           {"e.py", "from app.core import till\nfrom app import (lamp)\n"}}),
    split("BesideANameOfThePackage",
          {{"a.py", "def run():\n    from app import VERSION, till  # late\n    till.open()\n"}},
          {{"a.py", "def run():\n    from app import VERSION\n"
                    "    from app.core import till  # late\n    till.open()\n"}}),
};

TEST_P(EngineMcpMoveSplit, EachNameIsTakenInItsTurn) {
    moves_there_and_back(GetParam());
}

INSTANTIATE_TEST_SUITE_P(Cases, EngineMcpMoveSplit, ::testing::ValuesIn(kCases),
                         [](const auto& c) { return c.param.test; });

} // namespace
