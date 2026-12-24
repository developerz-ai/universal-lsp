// What a template calls. Its names follow the rules of the language it is written in
// (resolve::program_of).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

TEST(ResolveTemplates, AnErbViewCallsAClassItNames) {
    const Files files{{"app/models/invoice.rb",
                       "class Invoice\n  def self.total_all\n  end\n\n  def total\n  end\nend\n"},
                      {"app/views/show.html.erb",
                       "<p id=\"total\"><%= Invoice.total_all %></p>\n<%= invoice.total %>\n"}};
    const auto found = edges(files);
    expect(found, "app/views/show.html.erb -calls[resolved]-> "
                  "app/models/invoice.rb:Invoice::total_all");
    EXPECT_EQ(found.find("app/views/show.html.erb -calls[resolved]-> "
                         "app/models/invoice.rb:Invoice::total\n"),
              std::string::npos)
        << "nothing says what `invoice` is\n"
        << found;
}

// An element's id is no Ruby name.
TEST(ResolveTemplates, AnElementOfAViewIsNothingRubyCalls) {
    const auto found = edges({{"app/models/a.rb", "class A\n  def go\n    total\n  end\nend\n"},
                              {"app/views/a.html.erb", "<p id=\"total\"></p>\n"}});
    EXPECT_EQ(found.find("a.html.erb:total"), std::string::npos) << found;
}

} // namespace
