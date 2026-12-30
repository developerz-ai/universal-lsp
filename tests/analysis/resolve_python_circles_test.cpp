// Modules that import each other, and what else a save of one Python module changes for a file that
// does not name it: the way goes by packages, by a list of names, by files that come at once. Each
// against a fresh graph.
#include "one_save.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;

class PythonCircle : public testing::TestWithParam<test::Save> {};

TEST_P(PythonCircle, LeavesWhatAFreshGraphSays) {
    for (const auto start : {test::Start::extracted, test::Start::restored}) {
        test::leaves_what_a_fresh_graph_says(GetParam(), start);
    }
}

const std::string kRun = "def run():\n    return 1\n\n\n";
const std::string kGo = "\n\ndef go():\n    run()\n";
const std::string kViews = "from app import run\n" + kGo;
const std::string kLimit = "LIMIT = 3\n";

/// app/__init__.py, which is read by `run` of a library until its own stands below `import`.
std::string app(const std::string& import) {
    return "from lib import run\n" + import + "\n\n\n" + kRun;
}

INSTANTIATE_TEST_SUITE_P(
    ClosedOrBroken, PythonCircle,
    testing::Values(test::Save{"by a package on the way that comes",
                               {{"kit/deep/x.py", kLimit},
                                {"app/__init__.py", app("from kit.deep.x import LIMIT")},
                                {"views.py", kViews}},
                               {{"kit/__init__.py", "import views\n"}}},
                    test::Save{"by one that goes",
                               {{"kit/__init__.py", "import views\n"},
                                {"kit/deep/x.py", kLimit},
                                {"app/__init__.py", app("from kit.deep.x import LIMIT")},
                                {"views.py", kViews}},
                               {{"kit/__init__.py", ""}}},
                    test::Save{"by the package further down",
                               {{"kit/deep/x.py", kLimit},
                                {"app/__init__.py", app("from kit.deep.x import LIMIT")},
                                {"views.py", kViews}},
                               {{"kit/deep/__init__.py", "import views\n"}}},
                    test::Save{"by a listed file that comes",
                               {{"kit/__init__.py", "__all__ = [\"late\"]\n"},
                                {"app/__init__.py", app("from kit import *")},
                                {"views.py", kViews}},
                               {{"kit/late.py", "import views\n"}}},
                    test::Save{"by one that goes, of a list",
                               {{"kit/__init__.py", "__all__ = [\"late\"]\n"},
                                {"kit/late.py", "import views\n"},
                                {"app/__init__.py", app("from kit import *")},
                                {"views.py", kViews}},
                               {{"kit/late.py", ""}}},
                    test::Save{"by a file that is listed from now on",
                               {{"kit/__init__.py", "__all__ = []\n"},
                                {"kit/late.py", "import views\n"},
                                {"app/__init__.py", app("from kit import *")},
                                {"views.py", kViews}},
                               {{"kit/__init__.py", "__all__ = [\"late\"]\n"}}},
                    test::Save{"by one that is listed no more",
                               {{"kit/__init__.py", "__all__ = [\"late\"]\n"},
                                {"kit/late.py", "import views\n"},
                                {"app/__init__.py", app("from kit import *")},
                                {"views.py", kViews}},
                               {{"kit/__init__.py", "__all__ = []\n"}}},
                    test::Save{"by two files at once, the first by the second",
                               {{"app/__init__.py", app("from .far import LIMIT")},
                                {"app/far.py", kLimit},
                                {"views.py", kViews}},
                               {{"app/far.py", "from .near import LIMIT\n"},
                                {"app/near.py", "import views\n\n" + kLimit}}},
                    test::Save{"by two files at once, the second by the first",
                               {{"app/__init__.py", app("from .far import LIMIT")},
                                {"app/far.py", kLimit},
                                {"views.py", kViews}},
                               {{"app/near.py", "import views\n\n" + kLimit},
                                {"app/far.py", "from .near import LIMIT\n"}}},
                    test::Save{"in the middle of the way",
                               {{"app/__init__.py", app("from .far import LIMIT")},
                                {"app/far.py", "import mid\n\n" + kLimit},
                                {"mid.py", "import views\n"},
                                {"views.py", kViews}},
                               {{"mid.py", kLimit}}},
                    test::Save{"by an import that a function has from now on",
                               {{"app/__init__.py", app("from .far import LIMIT")},
                                {"app/far.py", "import views\n\n" + kLimit},
                                {"views.py", kViews}},
                               {{"app/far.py", kLimit + "\n\ndef look():\n    import views\n"}}},
                    test::Save{"by a nearer file of the name that goes",
                               {{"app/__init__.py", app("from mid import LIMIT")},
                                {"mid/__init__.py", kLimit},
                                {"mid.py", "import views\n\n" + kLimit},
                                {"views.py", kViews}},
                               {{"mid/__init__.py", ""}}}));

const std::string kSub = "from pkg import sub\n\n\ndef go():\n    sub()\n";
const std::string kStore = "def open():\n    return 1\n";
const std::string kTill = "class Till:\n    def open(self):\n        return 1\n";

INSTANTIATE_TEST_SUITE_P(
    WhereTheImportsLead, PythonCircle,
    testing::Values(
        test::Save{"a package runs its file of the name",
                   {{"pkg/__init__.py", "def sub():\n    return 1\n\n\n" + kLimit},
                    {"pkg/sub.py", kStore},
                    {"use.py", kSub}},
                   {{"pkg/__init__.py",
                     "def sub():\n    return 1\n\n\nfrom .sub import open as show\n" + kLimit}}},
        test::Save{"and does by a file that comes",
                   {{"pkg/__init__.py", "from .sub.deep import LIMIT\n\n\ndef sub():\n"
                                        "    return 1\n"},
                    {"pkg/sub/__init__.py", kStore},
                    {"use.py", kSub}},
                   {{"pkg/sub/deep.py", kLimit}}},
        test::Save{"a package hides its file from now on",
                   {{"pkg/__init__.py", kLimit},
                    {"pkg/x.py", "from a import run\n"},
                    {"a.py", app("from pkg import x")},
                    {"use.py", "from pkg.x import run\n" + kGo}},
                   {{"pkg/__init__.py", "x = 1\n"}}},
        test::Save{"and does no more",
                   {{"pkg/__init__.py", "x = 1\n"},
                    {"pkg/x.py", "from a import run\n"},
                    {"a.py", app("from pkg import x")},
                    {"use.py", "from pkg.x import run\n" + kGo}},
                   {{"pkg/__init__.py", kLimit}}},
        test::Save{"a module lists its own list, and a star brings that",
                   {{"own.py", kRun},
                    {"a.py", "__all__ = []\nfrom b import *\n"},
                    {"b.py", "__all__ = [\"run\"]\n\n\n" + kRun},
                    {"use.py", "from own import run\nfrom a import *\n" + kGo}},
                   {{"b.py", "__all__ = [\"run\", \"__all__\"]\n\n\n" + kRun}}},
        test::Save{"a folder is a package that has another of the name",
                   {{"shop/tills.py", kStore},
                    {"shop/old.py", "class tills:\n    @staticmethod\n    def open():\n"
                                    "        return 2\n"},
                    {"use.py", "import shop.tills\n\n\ndef go():\n    shop.tills.open()\n"}},
                   {{"shop/__init__.py", "from .old import tills\n"}}},
        test::Save{"and is, behind another module",
                   {{"shop/tills.py", kStore},
                    {"hub.py", "import shop.tills as desk\n"},
                    {"use.py", "from hub import desk\n\n\ndef go():\n    desk.open()\n"}},
                   {{"shop/__init__.py", "from lib import tills\n"}}},
        test::Save{"a module comes to have another by its plain import",
                   {{"hub.py", kLimit},
                    {"store.py", kStore},
                    {"other.py", kStore},
                    {"use.py", "from hub import store\n\n\ndef go():\n    store.open()\n"}},
                   {{"hub.py", "import store\n\n" + kLimit}}}));

/// `Till` of hub.py is a.py's, and then b.py's.
test::Save another_till(const std::string& name, const std::string& hub, const std::string& use) {
    return {name,
            {{"a.py", kTill},
             {"b.py", kTill},
             {"hub.py", "from a import Till\n\n\n" + hub},
             {"use.py", use}},
            {{"hub.py", "from b import Till\n\n\n" + hub}}};
}

INSTANTIATE_TEST_SUITE_P(
    OfAnotherClass, PythonCircle,
    testing::Values(
        another_till("what is taken of a module", "",
                     "from hub import Till\n\n\ndef go(till: Till):\n    till.open()\n"),
        another_till("what a function makes", "def make() -> Till:\n    return Till()\n",
                     "from hub import make\n\n\ndef go():\n    make().open()\n"),
        another_till("what a class is built on", "class Low(Till):\n    pass\n",
                     "from hub import Low\n\n\ndef go(low: Low):\n    low.open()\n"),
        another_till("what an attribute holds",
                     "class Shop:\n    def __init__(self):\n        self.till = Till()\n",
                     "from hub import Shop\n\n\ndef go(shop: Shop):\n    shop.till.open()\n"),
        another_till("what a variable holds", "till = Till()\n",
                     "from hub import till\n\n\ndef go():\n    till.open()\n"),
        test::Save{"what comes after a class in the order of another",
                   {{"a.py", kTill},
                    {"b.py", kTill},
                    {"top.py", "class Top:\n    def open(self):\n        super().open()\n"},
                    {"hub.py", "from a import Till\nfrom top import Top\n\n\n"
                               "class Low(Top, Till):\n    pass\n"}},
                   {{"hub.py", "from b import Till\nfrom top import Top\n\n\n"
                               "class Low(Top, Till):\n    pass\n"}}},
        test::Save{"a base that is a guess from now on",
                   {{"a.py", kTill},
                    {"hub.py", "from a import Till\n"},
                    {"low.py", "from hub import Till\n\n\nclass Low(Till):\n    pass\n"},
                    {"use.py", "from low import Low\n\n\ndef go():\n    Low().open()\n"}},
                   {{"hub.py", "try:\n    from a import Till\nexcept ImportError:\n"
                               "    Till = object\n"}}},
        test::Save{"what a test is given by an import",
                   {{"shop/fixtures.py", "import pytest\n\n\n@pytest.fixture\ndef till():\n"
                                         "    return 1\n"},
                    {"tests/test_a.py", "def test_a(till):\n    assert till\n"}},
                   {{"tests/conftest.py", "from shop.fixtures import till\n"}}}));

} // namespace
