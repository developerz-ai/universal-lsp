// A program quoted in a string (`<<~RUBY`): who uses what it defines, and that nothing calls
// it unused.
#include "engine/index/architecture.hpp"
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <set>
#include <string>

namespace ulsp::test {
namespace {

using QuotedUses = NameUses;

const Files kStub{{"spec/a_spec.rb",
                   "def stub\n  run(<<~RUBY)\n    class Order\n      def total\n        tax\n"
                   "      end\n\n      def tax\n      end\n    end\n    Order.new.total\n"
                   "  RUBY\nend\n\ndef check(x)\n  x.total\nend\n"},
                  {"app/order.rb", "class Order\n  def total\n  end\nend\n"},
                  {"app/bill.rb", "class Bill\n  def go(x)\n    x.total\n  end\nend\n"}};

TEST_F(QuotedUses, OfAStubStandInItsString) {
    load(kStub);
    EXPECT_EQ(told("stub::Order::total"), (std::set<std::string>{"spec/a_spec.rb:11"}));
    EXPECT_EQ(told("stub::Order"), (std::set<std::string>{"spec/a_spec.rb:11"}));
}

// The name the program has too is the program's to whoever asks for it.
TEST_F(QuotedUses, AStubIsMeantOnlyWhereNothingElseIs) {
    load(kStub);
    const auto rows = indexer::resolve_symbol(*snap_, "Order");
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(snap_->symbols().path(rows.front()), "app/order.rb");
    EXPECT_EQ(indexer::resolve_symbol(*snap_, "tax").size(), 1U);
}

TEST_F(QuotedUses, NothingInAStringIsCalledUnused) {
    load({{"app/a.rb", "class Job\n  def go\n    run(<<~RUBY)\n      def quoted\n      end\n"
                       "    RUBY\n  end\n\n  def alone\n  end\nend\n"}});
    std::set<std::string> names;
    for (const auto row : indexer::unreferenced(*snap_, snap_->languages(),
                                                {.include_exported = true, .paths = {}})) {
        names.emplace(snap_->symbols().name(row));
    }
    EXPECT_TRUE(names.contains("alone"));
    EXPECT_FALSE(names.contains("quoted"));
}

// The Bash grammar takes a pattern's quote for one that opens a string, and all that follows for
// what is in strings and what is between them (kubernetes, cluster/get-kube.sh).
TEST_F(QuotedUses, WhereTheGrammarLostCountOfTheQuotesIsUnexplained) {
    const std::string head = "open_till() {\n  echo open\n}\n\n";
    load(
        {{"plain.sh", head + "cp \"${u//'https://x/'/gs://}\" b\necho \"Couldn't\"\nopen_till\n"}});
    EXPECT_EQ(told("open_till"), (std::set<std::string>{"plain.sh:7"}));
    load({{"nested.sh", head + "if [ -n \"$u\" ]; then\n"
                               "  cp \"${u//'https://x/'/gs://}\" \"${file}\"\n"
                               "  echo \"Couldn't find gcloud, curl, or wget.  Bailing out.\"\n"
                               "fi\nopen_till\n"}});
    EXPECT_EQ(told("open_till"), (std::set<std::string>{"nested.sh:9"}));
    load({{"inside_out.sh", head + "f() {\n  cp \"${u//'x/'/gs}\"\n  echo \"Couldn't\"\n"
                                   "  open_till now\n  # like BIN\"\n  tar \"$t\"\n}\n"}});
    EXPECT_EQ(told("open_till"), (std::set<std::string>{"inside_out.sh:8"}));
    // The period of the comment above is none in front of the name.
    load({{"net.sh", head + "ips=\"${ips:+${ips};}${ip}/32\"\n# All tills of the net.\n"
                            "open_till \"$t\" &\n"}});
    EXPECT_EQ(told("open_till"), (std::set<std::string>{"net.sh:7"}));
    // What is well formed around it is read as ever: a comment and a sentence use nothing.
    load({{"said.sh", head + "# open_till opens it\nhelp() {\n  echo \"no open_till here\"\n}\n"
                             "cp \"${u//'https://x/'/gs://}\" b\n"}});
    EXPECT_EQ(told("open_till"), std::set<std::string>{});
}

} // namespace
} // namespace ulsp::test
