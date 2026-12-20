// Ruby spells what a name is: `GET` is a constant and never `def GET`.
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

namespace {

using namespace ulsp::analysis;

/// The reference edges that leave `from`, one per line.
std::string edges_from(const std::map<std::string, std::string>& files, const std::string& from) {
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
    test::load(g, files);
    std::string out;
    for (const auto& edge : g.dump_edges()) {
        if (edge.starts_with(from + " -") && edge.find(" -contains[") == std::string::npos) {
            out += edge.substr(from.size() + 1) + "\n";
        }
    }
    return out;
}

TEST(RubyNames, AConstantIsNeverTheMethodOfItsName) {
    const std::map<std::string, std::string> files{
        {"constants.rb", "module Web\n  GET = 'GET'\nend\n"},
        {"request.rb", "module Web\n  class Request\n"
                       "    def get?; verb == GET; end\n"
                       "    def path?; verb == Web::GET; end\n"
                       "    def GET; end\n"
                       "    def read; GET(); end\n"
                       "  end\nend\n"}};
    const std::string constant = "-references[resolved]-> constants.rb:Web::GET\n";
    EXPECT_NE(edges_from(files, "request.rb:Web::Request::get?").find(constant), std::string::npos);
    EXPECT_NE(edges_from(files, "request.rb:Web::Request::path?").find(constant),
              std::string::npos);
    EXPECT_EQ(edges_from(files, "request.rb:Web::Request::get?").find("Request::GET"),
              std::string::npos);
    EXPECT_EQ(edges_from(files, "request.rb:Web::Request::read"),
              "-calls[resolved]-> request.rb:Web::Request::GET\n");
}

TEST(RubyNames, AClassAndAModuleAreConstantsToo) {
    const std::map<std::string, std::string> files{
        {"a.rb", "module Shapes\n  class Circle; end\nend\n"},
        {"b.rb", "def kinds; [Shapes, Shapes::Circle]; end\n"}};
    EXPECT_EQ(edges_from(files, "b.rb:kinds"), "-references[name_unique]-> a.rb:Shapes\n"
                                               "-references[resolved]-> a.rb:Shapes::Circle\n");
}

TEST(RubyNames, AConstantInAHashDoesNotTypeItsKey) {
    const auto facts = test::extract("ruby", "def call; run(store: Store); store.get; end\n");
    EXPECT_EQ(facts.bindings.size(), 0U);
}

TEST(RubyNames, ASymbolNamesItsMethodWithoutTheColon) {
    const std::string source = "class Handler\n  attr_accessor :realm, :app\n"
                               "  attr_writer :quiet\n  alias :area :app\nend\n";
    const auto facts = test::extract("ruby", source);
    for (const std::string name : {"realm", "app", "area"}) {
        const auto def = test::find_def(facts, "Handler::" + name);
        ASSERT_NE(def, extract::kNone) << name;
        EXPECT_EQ(facts.defs.kind[def], extract::DefKind::method);
        const auto& range = facts.defs.name_range[def];
        EXPECT_EQ(source.substr(range.bytes.begin, name.size()), name);
        EXPECT_EQ(range.bytes.end - range.bytes.begin, name.size());
        EXPECT_EQ(source[range.bytes.begin - 1], ':');
    }
    EXPECT_EQ(test::find_def(facts, "Handler::realm::app"), extract::kNone);
    EXPECT_EQ(test::find_def(facts, "Handler::quiet"), extract::kNone) << "a writer only";
    for (const std::string name : {"realm=", "app=", "quiet="}) {
        const auto def = test::find_def(facts, "Handler::" + name);
        ASSERT_NE(def, extract::kNone) << name;
        EXPECT_EQ(facts.str(facts.defs.name[def]), name);
        EXPECT_EQ(facts.defs.parent[def], test::find_def(facts, "Handler"));
    }
}

TEST(RubyNames, AnAttributeIsCalledLikeAMethod) {
    EXPECT_EQ(edges_from({{"a.rb", "class A\n  attr_reader :realm\n  def go; realm; end\nend\n"}},
                         "a.rb:A::go"),
              "-calls[resolved]-> a.rb:A::realm\n");
}

TEST(RubyNames, AnAssignmentCallsTheSetterAndNeverTheGetter) {
    const std::map<std::string, std::string> files{
        {"a.rb", "class Gauge\n"
                 "  attr_accessor :unit\n"
                 "  def level; @level; end\n"
                 "  def level=(v); @level = v; end\n"
                 "  def height; 1; end\n"
                 "  def set; self.level = 2; end\n"
                 "  def rename; self.unit = 'cm'; end\n"
                 "  def grow; self.height = 2; end\n"
                 "  def both; self.level += 1; end\n"
                 "  def many; self.level, self.unit = 1, 2; end\n"
                 "end\n"}};
    EXPECT_EQ(edges_from(files, "a.rb:Gauge::set"), "-calls[resolved]-> a.rb:Gauge::level=\n");
    EXPECT_EQ(edges_from(files, "a.rb:Gauge::rename"), "-calls[resolved]-> a.rb:Gauge::unit=\n");
    EXPECT_EQ(edges_from(files, "a.rb:Gauge::grow"), "") << "there is no height=";
    EXPECT_EQ(edges_from(files, "a.rb:Gauge::both"), "-calls[resolved]-> a.rb:Gauge::level\n"
                                                     "-calls[resolved]-> a.rb:Gauge::level=\n");
    EXPECT_EQ(edges_from(files, "a.rb:Gauge::many"), "-calls[resolved]-> a.rb:Gauge::level=\n"
                                                     "-calls[resolved]-> a.rb:Gauge::unit=\n");
    EXPECT_EQ(edges_from(files, "a.rb:Gauge::level="), "") << "its own name is no use of level";
}

TEST(RubyNames, AnAssignmentStillTypesItsTarget) {
    EXPECT_EQ(edges_from({{"a.rb", "class Repo\n  def find; end\nend\n"
                                   "class App\n  def set; self.repo = Repo.new; end\n"
                                   "  def go; self.repo.find; end\nend\n"}},
                         "a.rb:App::go"),
              "-calls[heuristic]-> a.rb:Repo::find\n");
}

} // namespace
