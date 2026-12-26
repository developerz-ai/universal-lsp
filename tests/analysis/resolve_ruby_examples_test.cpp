// What an example group of RSpec defines and what it describes, the methods of a script, and what
// `private` rules out (RubyLookup::of_a_block, RubyLookup::refuses, extract/ruby_examples.hpp).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// The definitions called `name` that something in `from` uses, each once and by place:
/// "certain till.rb:2, candidate door.rb:2".
std::string used(const Files& files, std::string_view from, std::string_view name) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin(), test::kFixtureRoot);
    test::load(g, files);
    const auto& r = g.resolver();
    std::map<std::string, std::string> places;
    for (resolve::FileId f = 0; f < r.file_end(); ++f) {
        if (r.path(f) != from) {
            continue;
        }
        for (const auto& e : r.edges(f)) {
            if (e.to.def == extract::kNone || e.kind == graph::EdgeKind::contains) {
                continue;
            }
            const auto& to = r.surface(e.to.file);
            if (to.str(to.defs.name[e.to.def]) == name) {
                auto& kind = places[std::string(r.path(e.to.file)) + ":" +
                                    std::to_string(to.defs.range[e.to.def].start_line + 1)];
                kind = graph::is_candidate(e.kind) && kind != "certain" ? "candidate" : "certain";
            }
        }
    }
    std::string out;
    for (const auto& [place, kind] : places) {
        out.append(out.empty() ? "" : ", ").append(kind).append(" ").append(place);
    }
    return out;
}

/// Two classes with a `close`, on line 2 of each.
const Files kShop{{"till.rb", "class Till\n  def close\n  end\n\n  def self.open\n  end\nend\n"},
                  {"door.rb", "class Door\n  def close\n  end\n\n  def self.open\n  end\nend\n"}};

struct ExampleCase {
    const char* what;
    std::string spec; // of a spec file beside kShop
    std::string_view name;
    std::string expected;
};

void PrintTo(const ExampleCase& c, std::ostream* out) {
    *out << c.what;
}

class RubyExamples : public testing::TestWithParam<ExampleCase> {};

TEST_P(RubyExamples, UseWhatTheirGroupGives) {
    auto files = kShop;
    files["spec/a_spec.rb"] = GetParam().spec;
    EXPECT_EQ(used(files, "spec/a_spec.rb", GetParam().name), GetParam().expected);
}

const std::string kGuess = "candidate door.rb:2, candidate till.rb:2";

INSTANTIATE_TEST_SUITE_P(
    Classes, RubyExamples,
    ::testing::Values(
        ExampleCase{"a class method of the class described",
                    "RSpec.describe Till do\n  it { described_class.open }\nend\n", "open",
                    "certain till.rb:5"},
        ExampleCase{"an instance of it",
                    "RSpec.describe Till do\n  it { described_class.new.close }\nend\n", "close",
                    "certain till.rb:2"},
        ExampleCase{"one a variable holds",
                    "describe Till do\n  it do\n    t = described_class.new\n    t.close\n"
                    "  end\nend\n",
                    "close", "certain till.rb:2"},
        ExampleCase{"the class itself is used",
                    "describe Till do\n  it { build(described_class) }\nend\n", "Till",
                    "certain till.rb:1"},
        ExampleCase{"a group with a title is of the class around it",
                    "describe Till do\n  describe \"#close\" do\n"
                    "    it { described_class.open }\n  end\nend\n",
                    "open", "certain till.rb:5"},
        ExampleCase{"a group of another class is of that",
                    "describe Till do\n  describe Door do\n    it { described_class.open }\n"
                    "  end\nend\n",
                    "open", "certain door.rb:5"},
        ExampleCase{"and ends where it does",
                    "describe Till do\n  describe Door do\n  end\n\n"
                    "  it { described_class.open }\nend\n",
                    "open", "certain till.rb:5"},
        ExampleCase{"one from the top level, beside a nearer one",
                    "module Shop\n  class Till\n    def self.open\n    end\n  end\n\n"
                    "  describe ::Till do\n    it { described_class.open }\n  end\nend\n",
                    "open", "certain till.rb:5"},
        ExampleCase{"that class itself",
                    "module Shop\n  class Till\n  end\n\n"
                    "  describe ::Till do\n    it { build(described_class) }\n  end\nend\n",
                    "Till", "certain till.rb:1"},
        ExampleCase{"a group that describes no class",
                    "describe \"a till\" do\n  it { described_class.new.close }\nend\n", "close",
                    kGuess},
        ExampleCase{"a subject nobody defines is an instance",
                    "describe Till do\n  it { subject.close }\nend\n", "close",
                    "certain till.rb:2"},
        ExampleCase{"a subject that is defined is what its block gives",
                    "describe Till do\n  subject { Door.new }\n  it { subject.close }\nend\n",
                    "close", "certain door.rb:2"},
        ExampleCase{"by its own name too",
                    "describe Till do\n  subject(:it_is) { described_class.new }\n"
                    "  it { it_is.close }\nend\n",
                    "close", "certain till.rb:2"},
        ExampleCase{"a let", "describe \"x\" do\n  let(:t) { Till.new }\n  it { t.close }\nend\n",
                    "close", "certain till.rb:2"},
        ExampleCase{"the let of the innermost group",
                    "describe \"x\" do\n  let(:t) { Till.new }\n  context \"y\" do\n"
                    "    let(:t) { Door.new }\n    it { t.close }\n  end\nend\n",
                    "close", "certain door.rb:2"},
        ExampleCase{"a let whose block may give something else",
                    "describe \"x\" do\n  let(:t) do\n    Till.new\n  rescue Late\n    nil\n"
                    "  end\n  it { t.close }\nend\n",
                    "close", kGuess},
        ExampleCase{"a let that says no class",
                    "describe \"x\" do\n  let(:t) { create(:till) }\n  it { t.close }\nend\n",
                    "close", kGuess}));

// A `def` on line 2 or 3 of a group, called in several places.
INSTANTIATE_TEST_SUITE_P(
    Helpers, RubyExamples,
    ::testing::Values(
        ExampleCase{"of the group", "describe \"x\" do\n  def pay\n  end\n\n  it { pay }\nend\n",
                    "pay", "certain spec/a_spec.rb:2"},
        ExampleCase{"of a group around it",
                    "describe \"x\" do\n  def pay\n  end\n\n  context \"y\" do\n"
                    "    it { pay }\n  end\nend\n",
                    "pay", "certain spec/a_spec.rb:2"},
        ExampleCase{"none of the group beside it",
                    "describe \"x\" do\n  def pay\n  end\nend\n\ndescribe \"y\" do\n"
                    "  it { pay }\nend\n",
                    "pay", ""},
        ExampleCase{"each group has its own",
                    "describe \"x\" do\n  def pay\n  end\nend\n\ndescribe \"y\" do\n"
                    "  def pay\n  end\n\n  it { pay }\nend\n",
                    "pay", "certain spec/a_spec.rb:7"},
        // Which `rate` a helper runs with is the example's to say.
        ExampleCase{"a helper may run with what a nested group has",
                    "describe \"x\" do\n  let(:rate) { 1 }\n  def pay\n    rate\n  end\n\n"
                    "  context \"y\" do\n    let(:rate) { 2 }\n  end\nend\n",
                    "rate", "candidate spec/a_spec.rb:2, candidate spec/a_spec.rb:8"},
        ExampleCase{"and an example does not",
                    "describe \"x\" do\n  let(:rate) { 1 }\n  it { rate }\n\n"
                    "  context \"y\" do\n    let(:rate) { 2 }\n  end\nend\n",
                    "rate", "certain spec/a_spec.rb:2"},
        ExampleCase{"a class in the group does not have it",
                    "describe \"x\" do\n  def pay\n  end\n\n  class Clerk\n    def go\n"
                    "      pay\n    end\n  end\nend\n",
                    "pay", ""},
        ExampleCase{"nor does it have what a class without a name has",
                    "describe \"x\" do\n  before do\n    stub(Class.new do\n      def pay\n"
                    "      end\n    end)\n  end\n\n  it { pay }\nend\n",
                    "pay", ""},
        ExampleCase{"a class without a name has its own",
                    "describe \"x\" do\n  let(:k) do\n    Class.new do\n      def pay\n"
                    "      end\n    end\n  end\n\n  it { pay }\nend\n",
                    "pay", ""}));

TEST(RubyScripts, AMethodOfAScriptIsCalledInIt) {
    const std::string rake = "def sweep\nend\n\nnamespace :db do\n  def tidy\n  end\n\n"
                             "  task :clean do\n    sweep\n    tidy\n  end\nend\n\n"
                             "class Broom\n  def go\n    sweep\n  end\nend\n";
    const Files files{{"lib/tasks/db.rake", rake}};
    EXPECT_EQ(used(files, "lib/tasks/db.rake", "sweep"), "certain lib/tasks/db.rake:1");
    EXPECT_EQ(used(files, "lib/tasks/db.rake", "tidy"), "certain lib/tasks/db.rake:5");
}

TEST(RubyScripts, AClassWithAMethodOfThatNameCallsItsOwn) {
    EXPECT_EQ(used({{"run.rb", "def sweep\nend\n\nclass Broom\n  def go\n    sweep\n  end\n\n"
                               "  def sweep\n  end\nend\n"}},
                   "run.rb", "sweep"),
              "certain run.rb:9");
    EXPECT_EQ(used({{"run.rb", "def sweep\nend\n\nclass Broom\n  def go\n    sweep\n  end\n"
                               "end\n"}},
                   "run.rb", "sweep"),
              "candidate run.rb:1")
        << "an ancestor that is not here may have one";
}

// No other file can name a method of an example group.
TEST(RubyGroups, AreNoPartOfTheProgram) {
    const Files files{{"spec/a_spec.rb", "describe \"x\" do\n  def settle\n  end\n"
                                         "  let(:total) { 1 }\nend\n"},
                      {"app/bill.rb", "class Bill\n  def go(x)\n    x.settle\n    x.total\n"
                                      "    settle\n  end\nend\n"}};
    EXPECT_EQ(used(files, "app/bill.rb", "settle"), "");
    EXPECT_EQ(used(files, "app/bill.rb", "total"), "");
}

/// What `x.count`, `x` being anything, may call where Till has `body` from line 2 on, and Door
/// a public `count`.
std::string counted(const std::string& body) {
    return used({{"till.rb", "class Till\n" + body + "end\n"},
                 {"door.rb", "class Door\n  def count\n  end\nend\n"},
                 {"use.rb", "class Use\n  def go(x)\n    x.count\n  end\nend\n"}},
                "use.rb", "count");
}

TEST(RubyPrivate, IsCalledOnNothingButSelf) {
    const std::string door = "candidate door.rb:2";
    EXPECT_EQ(counted("  private\n\n  def count\n  end\n"), door);
    EXPECT_EQ(counted("  private def count\n  end\n"), door);
    EXPECT_EQ(counted("  def count\n  end\n  private :count\n"), door);
    EXPECT_EQ(counted("  private\n\n  attr_reader :count\n"), door);
    EXPECT_EQ(counted("  private attr_reader :count\n"), door);
    EXPECT_EQ(counted("  class << self\n    private\n\n    def count\n    end\n  end\n"), door);
}

TEST(RubyPrivate, EndsWhereAnotherWordSaysSo) {
    EXPECT_EQ(counted("  def count\n  end\n\n  private\n\n  def other\n  end\n"),
              "candidate door.rb:2, candidate till.rb:2");
    EXPECT_EQ(counted("  private\n\n  public\n\n  def count\n  end\n"),
              "candidate door.rb:2, candidate till.rb:6");
    EXPECT_EQ(counted("  private\n\n  def count\n  end\n  public :count\n"),
              "candidate door.rb:2, candidate till.rb:4");
    EXPECT_EQ(counted("  private\n\n  def count\n  end\n  public(*NAMES)\n"),
              "candidate door.rb:2, candidate till.rb:4");
    EXPECT_EQ(counted("  private :other\n\n  def count\n  end\n"),
              "candidate door.rb:2, candidate till.rb:4");
}

TEST(RubyPrivate, TheClassAndItsSubclassesCallIt) {
    const Files files{{"till.rb", "class Till\n  def go\n    count\n    self.count\n  end\n\n"
                                  "  private\n\n  def count\n  end\nend\n"},
                      {"sub.rb", "class Sub < Till\n  def run\n    count\n  end\nend\n"}};
    EXPECT_EQ(used(files, "till.rb", "count"), "certain till.rb:9");
    EXPECT_EQ(used(files, "sub.rb", "count"), "certain till.rb:9");
}

// What a call defines (plugins/ruby/queries/facts.scm).
TEST(RubyMacros, AScopeAndAMemberAreMethods) {
    const Files files{{"till.rb", "class Till\n  scope :late, -> { where(late: true) }\nend\n"},
                      {"point.rb", "Point = Struct.new(:side)\n"},
                      {"use.rb", "class Use\n  def go\n    Till.late\n    p = Point.new(1)\n"
                                 "    p.side\n  end\nend\n"}};
    EXPECT_EQ(used(files, "use.rb", "late"), "certain till.rb:2");
    EXPECT_EQ(used(files, "use.rb", "side"), "certain point.rb:1");
}

} // namespace
