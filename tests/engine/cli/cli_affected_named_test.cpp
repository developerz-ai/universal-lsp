// `ulsp affected` where `x.call` may run the `call` of any class: a test runs that of one class
// only if somebody on the way wrote the name of the class (index/made_by_name.hpp). And each way to
// have an instance without that, where the guess is all there is to go by.
#include "cli_fixture.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;
using Files = std::vector<std::pair<std::string, std::string>>;

class CliAffectedNamed : public CliFixture {
protected:
    /// The tests to run once line `line` of `path` changed, or all of it (0), in a repository of
    /// `files` alone.
    std::string affected(const Files& files, const std::string& path, int line) {
        fs::remove_all(repo());
        for (const auto& [name, text] : files) {
            spit(repo() / name, text);
        }
        EXPECT_EQ(run({"init"}).exit, Exit::ok);
        const auto n = std::to_string(line);
        const auto r = line == 0 ? run({"affected", path})
                                 : run({"affected", "--diff", "-"}, "--- a/" + path + "\n+++ b/" +
                                                                        path + "\n@@ -" + n + " +" +
                                                                        n + " @@\n-x\n+y\n");
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.err, "");
        return r.out;
    }

    static std::string minitest(const std::string& name, const std::string& body) {
        return "class " + name + "Test < Minitest::Test\n  def test_it\n" + body + "  end\nend\n";
    }

    static std::string pytest(const std::string& from, const std::string& name,
                              const std::string& asserted) {
        return from + "\n\n\ndef test_" + name + "():\n    assert " + asserted + "\n";
    }

    const std::pair<std::string, std::string> other_{"tests/test_other.py",
                                                     "def test_other():\n    assert 1\n"};
};

// The middleware of rack: each calls the next one, whatever it is. Nobody gives Lint a Files.
TEST_F(CliAffectedNamed, AMethodOfAClassIsRunByWhoReachesTheNameOfTheClass) {
    const auto app = [](const std::string& name, const std::string& given,
                        const std::string& call) {
        return "class " + name + "\n  def initialize(app)\n    @app = " + given +
               "\n  end\n\n  def call(env)\n    " + call + "\n  end\nend\n";
    };
    EXPECT_EQ(
        affected({{"lib/files.rb", app("Files", "app", "env")},
                  {"lib/lint.rb", app("Lint", "app", "@app.call(env)")},
                  {"lib/static.rb", app("Static", "Files.new(app)", "@app.call(env)")},
                  {"test/files_test.rb", minitest("Files", "    assert Files.new(1).call(2)\n")},
                  {"test/static_test.rb", minitest("Static", "    assert Static.new(1).call(2)\n")},
                  {"test/lint_test.rb",
                   minitest("Lint", "    assert Lint.new(->(env) { env }).call(2)\n")},
                  {"test/proc_test.rb",
                   minitest("Proc", "    app = ->(env) { env }\n    assert app.call(2)\n")}},
                 "lib/files.rb", 6),
        "test/files_test.rb\ntest/static_test.rb\n");
}

TEST_F(CliAffectedNamed, ASubclassIsHadThroughItsBase) {
    EXPECT_EQ(affected({{"pkg/doors.py",
                         "class Door:\n    def shut(self):\n        return 0\n\n\n"
                         "class Till(Door):\n    def close_all(self):\n        return 1\n"},
                        {"pkg/find.py", "from pkg.doors import Door\n\n\ndef first():\n"
                                        "    return Door.__subclasses__()[0]()\n"},
                        {"tests/test_till.py",
                         pytest("from pkg.doors import Till", "till", "Till().close_all()")},
                        {"tests/test_first.py",
                         pytest("from pkg.find import first", "first", "first().close_all()")},
                        other_},
                       "pkg/doors.py", 7),
              "tests/test_till.py\ntests/test_first.py\n");
}

TEST_F(CliAffectedNamed, AClassWithAMarkIsHadThroughWhoTookIt) {
    EXPECT_EQ(affected({{"pkg/reg.py", "known = {}\n\n\ndef register(kind):\n"
                                       "    known[kind.__name__] = kind\n    return kind\n"},
                        {"pkg/find.py", "import pkg.till\nfrom pkg.reg import known\n\n\n"
                                        "def made(name):\n    return known[name]()\n"},
                        {"pkg/till.py", "from pkg.reg import register\n\n\n@register\nclass Till:\n"
                                        "    def shut(self):\n        return 1\n"},
                        {"tests/test_till.py",
                         pytest("from pkg.till import Till", "till", "Till().shut()")},
                        {"tests/test_made.py", pytest("from pkg.find import made", "made",
                                                      "made(\"T\" + \"ill\").shut()")},
                        other_},
                       "pkg/till.py", 6),
              "tests/test_till.py\ntests/test_made.py\n");
}

TEST_F(CliAffectedNamed, AClassIsNamedInAStringToo) {
    EXPECT_EQ(affected({{"pkg/till.py", "class Till:\n    def shut(self):\n        return 1\n"},
                        {"pkg/load.py", "from importlib import import_module\n\n\ndef load(path):\n"
                                        "    module, name = path.rsplit(\".\", 1)\n"
                                        "    return getattr(import_module(module), name)()\n"},
                        {"tests/test_till.py",
                         pytest("from pkg.till import Till", "till", "Till().shut()")},
                        {"tests/test_load.py", pytest("from pkg.load import load", "load",
                                                      "load(\"pkg.till.Till\").shut()")},
                        other_},
                       "pkg/till.py", 2),
              "tests/test_till.py\ntests/test_load.py\n");
}

// A literal makes a String, whoever opens the class.
TEST_F(CliAffectedNamed, AClassOfTheLanguageIsHadWithoutItsName) {
    EXPECT_EQ(
        affected({{"lib/shout.rb", "class String\n  def shout\n    upcase\n  end\nend\n"},
                  {"test/named_test.rb", minitest("Named", "    assert String.new(\"a\").shout\n")},
                  {"test/literal_test.rb", minitest("Literal", "    assert \"a\".shout\n")},
                  {"test/other_test.rb", minitest("Other", "    assert 1\n")}},
                 "lib/shout.rb", 2),
        "test/named_test.rb\ntest/literal_test.rb\n");
}

// `x.shut()` means the method of either class, by one set of candidates, and the walk is given a
// set once: the class that has no use for it leaves it to the one that has.
TEST_F(CliAffectedNamed, AGuessThatOneClassLeavesIsAnothers) {
    const Files files{
        {"pkg/doors.py", "class Door:\n    def shut(self):\n        return 0\n\n\n"
                         "class Till(Base):\n    def shut(self):\n        return 1\n"},
        {"pkg/use.py", "def use(x):\n    return x.shut()\n"},
        {"tests/test_use.py", pytest("from pkg.use import use", "use", "use(1)")},
        {"tests/test_door.py",
         pytest("from pkg.doors import Door, Till", "door", "Door().shut() + Till().shut()")},
        other_};
    EXPECT_EQ(affected(files, "pkg/doors.py", 0), "tests/test_door.py\ntests/test_use.py\n");
    EXPECT_EQ(affected(files, "pkg/doors.py", 2), "tests/test_door.py\n");
}

} // namespace
} // namespace ulsp::test
