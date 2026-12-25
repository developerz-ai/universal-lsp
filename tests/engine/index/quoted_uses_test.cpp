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

} // namespace
} // namespace ulsp::test
