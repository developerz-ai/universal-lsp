// A program quoted in a string of another (`<<~RUBY`, `R"cpp(...)cpp"`, `sql`...``) is one of
// its own: nothing outside means what it defines. `<script>` of a page is real code.
#include "analysis/parse/injections.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;

using Files = std::map<std::string, std::string>;
using Edges = std::vector<std::string>;

/// The edges but for `contains`, each as "from -> to", " ?" after an uncertain one.
Edges edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    Edges out;
    for (const std::string& e : g.dump_edges()) {
        const auto kind = e.find(" -");
        const auto to = e.find("-> ");
        if (e.find(" -contains[") == std::string::npos) {
            out.push_back(e.substr(0, kind) + " -> " + e.substr(to + 3) +
                          (e.find("_candidate[") == std::string::npos ? "" : " ?"));
        }
    }
    std::ranges::sort(out); // not by the kind of the edge
    return out;
}

TEST(QuotedPrograms, AScriptInAStringIsNoneOfTheProgram) {
    EXPECT_EQ(edges({{"spec/chart_spec.rb", "def draw\n  page.execute_script(<<~JS)\n"
                                            "    const report = { size: 1 };\n"
                                            "    function resize() { return report.size; }\n"
                                            "    resize();\n  JS\nend\n"},
                     {"app/print.rb", "class Print\n  def go(report)\n    report.size\n"
                                      "    resize\n  end\nend\n"}}),
              (Edges{"spec/chart_spec.rb:draw -> spec/chart_spec.rb:draw.resize",
                     "spec/chart_spec.rb:draw.resize -> spec/chart_spec.rb:draw.report"}));
}

// What a test writes to a file stands for a gem, or hides the class of that name.
TEST(QuotedPrograms, AStubOfAClassIsNoBaseOfAnother) {
    const std::string stub = "def stub\n  File.write(\"a.rb\", <<~RUBY)\n"
                             "    module Records\n      class Base\n        def save; end\n"
                             "      end\n    end\n  RUBY\nend\n";
    const std::string page = "class Page < Records::Base\n  def go\n    save\n  end\nend\n";
    EXPECT_EQ(edges({{"spec/a_spec.rb", stub}, {"app/page.rb", page}}), Edges{});
    EXPECT_EQ(edges({{"spec/a_spec.rb", stub},
                     {"app/page.rb", page},
                     {"lib/records.rb",
                      "module Records\n  class Base\n    def save\n    end\n  end\nend\n"}}),
              (Edges{"app/page.rb:Page -> lib/records.rb:Records",
                     "app/page.rb:Page -> lib/records.rb:Records::Base",
                     "app/page.rb:Page::go -> lib/records.rb:Records::Base::save"}));
}

TEST(QuotedPrograms, EachStringHasItsOwnNames) {
    const std::string spec =
        "def first\n  run(<<~RUBY)\n    class Order\n"
        "      def total\n        tax\n      end\n\n"
        "      def tax\n      end\n    end\n    Order.new.total\n  RUBY\nend\n\n"
        "def second\n  run(<<~RUBY)\n    class Order\n    end\n"
        "    Order.new.total\n    Till.new.close\n  RUBY\nend\n";
    const auto found = edges({{"spec/run_spec.rb", spec},
                              {"app/till.rb", "class Till\n  def close\n  end\nend\n"},
                              {"app/order.rb", "class Order\n  def total\n  end\nend\n"},
                              {"app/use.rb", "class Use\n  def go = Order.new.total\nend\n"}});
    EXPECT_EQ(found,
              (Edges{"app/use.rb:Use::go -> app/order.rb:Order",
                     "app/use.rb:Use::go -> app/order.rb:Order::total",
                     "spec/run_spec.rb:first -> spec/run_spec.rb:first::Order",
                     "spec/run_spec.rb:first::Order::total -> spec/run_spec.rb:first::Order::tax",
                     "spec/run_spec.rb:second -> app/till.rb:Till",
                     "spec/run_spec.rb:second -> app/till.rb:Till::close ?",
                     "spec/run_spec.rb:second -> spec/run_spec.rb:second::Order"}))
        << "a name of the string's own is never the program's, and one it has not may be; what "
           "an expression in a string gives is not inferred";
}

// `Shop::Order` of a string that defines a `Shop` is no class of the program's.
TEST(QuotedPrograms, APathThatStartsInTheStringStaysInIt) {
    EXPECT_EQ(edges({{"spec/run_spec.rb", "def go\n  run(<<~RUBY)\n    module Shop\n    end\n"
                                          "    Shop::Order.new\n  RUBY\nend\n"},
                     {"app/order.rb", "module Shop\n  class Order\n  end\nend\n"}}),
              (Edges{"spec/run_spec.rb:go -> spec/run_spec.rb:go::Shop"}));
}

// The locals, the parameters and the methods around the string are not in it, nor its own
// outside.
TEST(QuotedPrograms, NoVariableCrossesTheQuotes) {
    const Files files{{"app/till.rb", "class Till\n  def close\n  end\nend\n"},
                      {"app/shop.rb", "class Shop\n  def close\n  end\nend\n"},
                      {"spec/a_spec.rb", "class Script\n  def helper\n  end\n\n  def inside\n"
                                         "    it = Till.new\n    run(<<~RUBY)\n      it.close\n"
                                         "      helper\n    RUBY\n  end\n\n  def outside(it)\n"
                                         "    run(<<~RUBY)\n      it = Shop.new\n    RUBY\n"
                                         "    it.close\n  end\nend\n"}};
    EXPECT_EQ(edges(files), (Edges{"spec/a_spec.rb:Script::inside -> app/shop.rb:Shop::close ?",
                                   "spec/a_spec.rb:Script::inside -> app/till.rb:Till",
                                   "spec/a_spec.rb:Script::inside -> app/till.rb:Till::close ?",
                                   "spec/a_spec.rb:Script::outside -> app/shop.rb:Shop",
                                   "spec/a_spec.rb:Script::outside -> app/shop.rb:Shop::close ?",
                                   "spec/a_spec.rb:Script::outside -> app/till.rb:Till::close ?"}));
}

TEST(QuotedPrograms, ATableInAStringIsNoStructOfTheCode) {
    EXPECT_EQ(
        edges({{"db/a.rb", "def up\n  execute(<<~SQL)\n    CREATE TABLE orders (id int);\n"
                           "  SQL\nend\n"},
               {"app/list.rb", "class List\n  def go(x)\n    x.id\n    orders\n  end\nend\n"}}),
        Edges{});
}

TEST(QuotedPrograms, ARawStringOfCppDeclaresAndIncludesNothing) {
    const auto found = edges({{"tests/a_test.cpp", "const char* text = R\"cpp(\n"
                                                   "#include \"../src/till.hpp\"\n"
                                                   "void drain() {}\nint gap = 1;\n)cpp\";\n"},
                              {"src/till.hpp", "void drain();\n"},
                              {"src/run.cpp", "#include \"till.hpp\"\nvoid run() { drain(); }\n"}});
    EXPECT_EQ(found,
              (Edges{"src/run.cpp -> src/till.hpp", "src/run.cpp:run -> src/till.hpp:drain"}));
}

// What is quoted in another language is meant by no name of this one, and the other way.
TEST(QuotedPrograms, ATemplatesTypeIsNoTypeOfTheScript) {
    const std::string schema = "export const schema = gql`\n  type User { id: ID }\n"
                               "  type Team { lead: User }\n`;\n";
    const auto found = edges({{"src/schema.ts", schema},
                              {"src/user.ts", "import { schema } from './schema';\n"
                                              "export interface Row { u: User; t: Team }\n"},
                              {"src/team.ts", "interface Team { name: string }\n"
                                              "const q = gql`type A { t: Team }`;\n"}});
    EXPECT_EQ(found,
              (Edges{"src/schema.ts:schema.Team.lead -> src/schema.ts:schema.User",
                     "src/user.ts -> src/schema.ts", "src/user.ts:Row.t -> src/team.ts:Team ?"}))
        << "an interface of a script may be meant, a type of a template never";
}

// All templates of one tag in a file are one document (#set! injection.combined).
TEST(QuotedPrograms, AFragmentIsSharedByTheTemplatesOfItsFile) {
    const std::string parts = "const part = gql`fragment Lead on User { id }`;\n"
                              "const all = gql`query All { user { ...Lead } } ${part}`;\n";
    const auto found = edges({{"src/a.ts", parts}});
    EXPECT_NE(std::ranges::find(found, "src/a.ts:all.All -> src/a.ts:part.Lead"), found.end())
        << testing::PrintToString(found);
}

// Code in a page, and C declared to LuaJIT, are parts of the program.
TEST(QuotedPrograms, AScriptOfAPageIsReal) {
    const auto page = edges({{"a.html", "<script>function pick() {}</script>\n"
                                        "<script>pick();</script>\n"}});
    EXPECT_EQ(page, (Edges{"a.html -> a.html:pick"}));
    const auto lua = edges({{"a.lua", "local ffi = require('ffi')\n"
                                      "ffi.cdef[[ int poll_all(int n); ]]\n"}});
    const auto facts = test::extract("lua", "local ffi = require('ffi')\n"
                                            "ffi.cdef[[ int poll_all(int n); ]]\n");
    EXPECT_EQ(facts.quoted_at(facts.defs.range.back().bytes.begin), extract::kNone);
}

TEST(QuotedPrograms, AQuotedTestOrImportIsNoneOfTheFile) {
    const auto facts = test::extract("ruby", "require \"json\"\n\nit \"runs\" do\n  run(<<~RUBY)\n"
                                             "    require \"till\"\n    it \"quoted\" do\n"
                                             "    end\n  RUBY\nend\n");
    ASSERT_EQ(facts.imports.size(), 1U);
    EXPECT_EQ(facts.str(facts.imports.spec[0]), "json");
    ASSERT_EQ(facts.tests.size(), 1U);
    EXPECT_EQ(facts.str(facts.tests.name[0]), "runs");
}

/// The languages whose injections are strings of a program, and those whose are its parts.
const std::map<std::string, bool> kQuotes{
    {"astro", false},     {"cpp", true},   {"elixir", false},    {"erb", false},
    {"heex", false},      {"html", false}, {"javascript", true}, {"lua", false},
    {"markdown", false},  {"ruby", true},  {"svelte", false},    {"tsx", true},
    {"typescript", true}, {"vue", false},
};

// A language that comes to hold others has to say which of the two its text is.
TEST(QuotedPrograms, EveryLanguageSaysWhatItsEmbeddedTextIs) {
    std::map<std::string, bool> found;
    for (const auto& language : parse::LanguageRegistry::builtin().languages()) {
        const auto* query = language->queries().injections();
        if (query == nullptr) {
            continue;
        }
        std::uint32_t apart = 0;
        for (std::uint32_t p = 0; p < query->pattern_count(); ++p) {
            apart += query->property(p, "injection.apart").has_value() ? 1U : 0U;
        }
        EXPECT_TRUE(apart == 0 || apart == query->pattern_count()) << language->id();
        found.emplace(std::string(language->id()), apart != 0);
    }
    EXPECT_EQ(found, kQuotes);
}

} // namespace
