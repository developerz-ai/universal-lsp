// The order Ruby looks a method up in: what a class prepends, the class, what it includes
// (the last first), then its superclass; `super` goes on from the class or module the
// method is written in (resolve/ruby_methods.cpp).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class RubyMixins : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(RubyMixins, AreAskedInRubysOrder) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Modules A, B and P and a class Base that all have `status`, and class C of `body`.
std::map<std::string, std::string> project(const std::string& body,
                                           const std::string& head = "class C < Base") {
    const auto with = [](const std::string& kind, const std::string& name) {
        return kind + " " + name + "\n  def status\n  end\nend\n";
    };
    return {{"a.rb", with("module", "A")},
            {"b.rb", with("module", "B")},
            {"p.rb", with("module", "P")},
            {"base.rb", with("class", "Base")},
            {"c.rb", head + "\n" + body + "  def go\n    status\n  end\nend\n"}};
}

EdgeCase go(const char* what, const std::string& body, const std::string& to,
            const std::string& expected) {
    return {what, project(body), "c.rb:C::go", to, expected};
}

const std::string kOwn = "  def status\n  end\n";

INSTANTIATE_TEST_SUITE_P(
    Order, RubyMixins,
    ::testing::Values(
        go("the superclass's, alone", "", "base.rb:Base::status", "certain"),
        go("a module before the superclass", "  include A\n", "a.rb:A::status", "certain"),
        go("the superclass's is not one then", "  include A\n", "base.rb:Base::status", "none"),
        go("the last module included first", "  include A\n  include B\n", "b.rb:B::status",
           "certain"),
        go("never the one before it", "  include A\n  include B\n", "a.rb:A::status", "none"),
        go("of one include, the first named", "  include A, B\n", "a.rb:A::status", "certain"),
        go("of one include, never the next", "  include A, B\n", "b.rb:B::status", "none"),
        go("an include again moves nothing", "  include A\n  include B\n  include A\n",
           "b.rb:B::status", "certain"),
        go("the class before a module", "  include A\n" + kOwn, "c.rb:C::status", "certain"),
        go("what is prepended before the class", "  prepend P\n" + kOwn, "p.rb:P::status",
           "certain"),
        go("the class's own is not one then", "  prepend P\n" + kOwn, "c.rb:C::status", "none"),
        go("prepended before included, in any order", "  prepend P\n  include A\n",
           "p.rb:P::status", "certain"),
        go("one that may not be prepended is a guess", "  prepend P if ENV['P']\n" + kOwn,
           "c.rb:C::status", "candidate"),
        go("and so is the module", "  prepend P if ENV['P']\n" + kOwn, "p.rb:P::status",
           "candidate"),
        go("one of a gem may have it", "  prepend Gem::Thing\n" + kOwn, "c.rb:C::status",
           "candidate")));

INSTANTIATE_TEST_SUITE_P(
    Ancestors, RubyMixins,
    ::testing::Values(
        // Base has A already: C's `include A` adds nothing, and B stands before both.
        EdgeCase{"a module the superclass has stays where it is",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  def status\n  end\nend\n"},
                  {"base.rb", "class Base\n  include A\nend\n"},
                  {"c.rb", "class C < Base\n  include B\n  include A\n  def go\n    status\n"
                           "  end\nend\n"}},
                 "c.rb:C::go",
                 "a.rb:A::status",
                 "none"},
        EdgeCase{"what an included module includes comes after it",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  include A\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  include B\n  def go\n    status\n  end\nend\n"}},
                 "c.rb:C::go",
                 "b.rb:B::status",
                 "certain"},
        EdgeCase{"what a module prepends comes before it",
                 {{"p.rb", "module P\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  prepend P\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  include B\n  def go\n    status\n  end\nend\n"}},
                 "c.rb:C::go",
                 "p.rb:P::status",
                 "certain"},
        EdgeCase{"on a value too",
                 {{"p.rb", "module P\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  prepend P\n  def status\n  end\nend\n"},
                  {"u.rb", "def run\n  C.new.status\nend\n"}},
                 "u.rb:run",
                 "p.rb:P::status",
                 "certain"},
        EdgeCase{"the last module extended first",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  extend A\n  extend B\n  def self.go\n    status\n"
                           "  end\nend\n"}},
                 "c.rb:C::go",
                 "b.rb:B::status",
                 "certain"},
        EdgeCase{"never the one extended before it",
                 {{"a.rb", "module A\n  def status\n  end\nend\n"},
                  {"b.rb", "module B\n  def status\n  end\nend\n"},
                  {"c.rb", "class C\n  extend A\n  extend B\n  def self.go\n    status\n"
                           "  end\nend\n"}},
                 "c.rb:C::go",
                 "a.rb:A::status",
                 "none"}));

/// Class C < Base (which includes Deep) includes A; `written` is where `super` is.
EdgeCase super_of(const char* what, const std::string& c, const std::string& from,
                  const std::string& to, const std::string& expected) {
    return {what,
            {{"a.rb", "module A\n  def save\n    super\n  end\nend\n"},
             {"base.rb", "class Base\n  def save(now)\n  end\n  def self.open\n  end\nend\n"},
             {"c.rb", c}},
            from,
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Super, RubyMixins,
    ::testing::Values(
        super_of("calls the superclass's method of its name",
                 "class C < Base\n  def save(now)\n    super\n  end\nend\n", "c.rb:C::save",
                 "base.rb:Base::save", "certain"),
        super_of("with arguments", "class C < Base\n  def save(now)\n    super(1)\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "certain"),
        super_of("a module included comes first",
                 "class C < Base\n  include A\n  def save(now)\n    super\n  end\nend\n",
                 "c.rb:C::save", "a.rb:A::save", "certain"),
        super_of("never the superclass's then",
                 "class C < Base\n  include A\n  def save(now)\n    super\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "none"),
        super_of("a class method's is the superclass's class method",
                 "class C < Base\n  def self.open\n    super\n  end\nend\n", "c.rb:C::open",
                 "base.rb:Base::open", "certain"),
        super_of("in a block, still the method's",
                 "class C < Base\n  def save(now)\n    [1].each { super }\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "certain"),
        super_of("no ancestor here has it",
                 "class C < Gem\n  def save(now)\n    super\n  end\nend\n", "c.rb:C::save",
                 "base.rb:Base::save", "none"),
        super_of("a module's is what comes after it in its only includer",
                 "class C < Base\n  include A\nend\n", "a.rb:A::save", "base.rb:Base::save",
                 "certain"),
        super_of("of two includers, one with none: a guess",
                 "class C < Base\n  include A\nend\nclass D\n  include A\nend\n", "a.rb:A::save",
                 "base.rb:Base::save", "candidate"),
        super_of("in a class with no name, no one's",
                 "class C < Base\n  def make\n    Class.new do\n      def save(now)\n"
                 "        super\n      end\n    end\n  end\nend\n",
                 "c.rb:C::save", "base.rb:Base::save", "none")));

// Superclasses of superclasses, and modules that include each other: neither runs away.
TEST(RubyAncestors, ALongChainAndACycleEnd) {
    std::string chain = "class C0\n  def status\n  end\nend\n";
    for (int i = 1; i <= 3000; ++i) {
        chain += "class C" + std::to_string(i) + " < C" + std::to_string(i - 1) + "\nend\n";
    }
    const EdgeCase deep{
        "",
        {{"a.rb", chain + "class Last < C3000\n  def go\n    status\n  end\nend\n"}},
        "a.rb:Last::go",
        "a.rb:C0::status",
        ""};
    EXPECT_NE(test::edge(deep), "certain") << "past what is asked: not known to be there";
    const EdgeCase cycle{"",
                         {{"a.rb", "class A < B\n  def go\n    super\n  end\nend\n"
                                   "class B < A\n  prepend M\nend\n"
                                   "module M\n  include N\nend\nmodule N\n  include M\nend\n"}},
                         "a.rb:A::go",
                         "a.rb:A::go",
                         ""};
    EXPECT_NE(test::edge(cycle), "certain");
}

} // namespace
