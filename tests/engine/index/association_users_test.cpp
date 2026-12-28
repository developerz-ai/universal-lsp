// Who uses a class through an association (engine/src/index/association_users.hpp): what calls it
// in the model that has it, and not all that names that model.
#include "engine/index/callers.hpp"
#include "index/association_users.hpp"
#include "index/far_tests.hpp"
#include "index/test_files.hpp"
#include "name_uses_fixture.hpp"

#include <set>
#include <span>
#include <string>

namespace ulsp::test {
namespace {

using Names = std::set<std::string>;

class AssociationUsers : public NameUses {
protected:
    /// A model `Order` with `lines`, and in its body `order`.
    void shop(const std::string& lines, const std::string& order, Files more = {}) {
        more.emplace_back("config/application.rb",
                          "module Shop\n  class Application\n  end\nend\n");
        more.emplace_back("app/models/application_record.rb",
                          "class ApplicationRecord < ActiveRecord::Base\nend\n");
        more.emplace_back("app/models/order.rb",
                          "class Order < ApplicationRecord\n  " + lines + "\n" + order + "end\n");
        more.emplace_back("app/models/line_item.rb",
                          "class LineItem < ApplicationRecord\n  belongs_to :order\nend\n");
        load(more);
    }

    std::string name(std::uint32_t node) const {
        return std::string(snap_->symbols().name(snap_->graph().ref(node).row));
    }

    /// The names of what `follow` leaves of the certain uses of `spec`, and "(...)" of each class
    /// that it took out.
    Names followed(const std::string& spec) const {
        indexer::AssociationUsers associations(*snap_);
        const auto held = node(spec);
        auto uses = indexer::uses_of(*snap_, held);
        std::erase_if(uses, [](const auto& e) {
            return !indexer::is_dependency(e.kind) || !indexer::certain(e);
        });
        const auto holders = associations.follow(held, uses);
        Names out;
        for (const auto& e : uses) {
            EXPECT_TRUE(indexer::certain(e));
            out.insert(name(e.node));
        }
        for (const auto& e : holders) {
            out.insert("(" + name(e.node) + ")");
        }
        return out;
    }

    static std::string method(const std::string& name, const std::string& body) {
        return "\n  def " + name + "\n    " + body + "\n  end\n";
    }
};

TEST_F(AssociationUsers, AreTheMethodsThatCallItOnThemselves) {
    const std::string body = method("total", "line_items.sum(&:price)") +
                             method("first", "self.line_items.first") +
                             method("sized", "transaction { line_items.size }") +
                             method("other", "Order.new.line_items.size + line_item") +
                             method("elsewhere", "cart.instance_eval { line_items }") +
                             method("self.all_of", "line_items") + method("quiet", "1");
    for (const std::string lines :
         {"has_many :line_items, dependent: :destroy", "has_and_belongs_to_many :line_items"}) {
        shop(lines, body);
        EXPECT_EQ(followed("LineItem"), (Names{"total", "first", "sized", "(Order)"})) << lines;
    }
}

TEST_F(AssociationUsers, OneIsCalledByItsOwnName) {
    shop("has_one :line_item", method("only", "line_item.price") + method("all", "line_items"));
    EXPECT_EQ(followed("LineItem"), (Names{"only", "(Order)"}));
    EXPECT_EQ(followed("Order"), (Names{"(LineItem)"})) << "`belongs_to :order` is one too";
}

// `delegate :price, to: :line_item` is `def price = line_item.price`.
TEST_F(AssociationUsers, AMethodThatHandsOnToItCallsIt) {
    shop("belongs_to :line_item", "  delegate :price, to: :line_item\n"
                                  "  delegate :size, to: :line_item, prefix: :item\n"
                                  "  delegate :weight, to: :cart\n"
                                  "  delegate :kinds, to: :class\n");
    EXPECT_EQ(followed("LineItem"), (Names{"price", "item_size", "(Order)"}));
    shop("has_many :line_items", "  delegate :size, to: :line_items\n");
    EXPECT_EQ(followed("LineItem"), (Names{"size", "(Order)"}));
}

// It is called what the model calls it, whatever its class is: `line_item` may be a column.
TEST_F(AssociationUsers, IsCalledByTheNameItIsGiven) {
    for (const std::string parts : {"has_many :parts, class_name: \"LineItem\"",
                                    "has_one :parts, class_name: \"LineItem\""}) {
        shop(parts, method("first", "parts.first") + method("column", "line_item"));
        EXPECT_EQ(followed("LineItem"), (Names{"first", "(Order)"})) << parts;
    }
    // Written without `_`, and as long, it is another.
    shop("has_many :line_items\n  has_many :lin_eitems, class_name: 'Order'",
         method("total", "line_items.size") + method("others", "lin_eitems.size"));
    EXPECT_EQ(followed("LineItem"), (Names{"total", "(Order)"}));
}

// `super` in it is the one that the association makes.
TEST_F(AssociationUsers, AMethodOfThatNameIsTheOneThatIsCalled) {
    const auto total = method("total", "line_items.sum(&:price)");
    shop("has_many :line_items", method("line_items", "super.sorted") + total);
    EXPECT_EQ(followed("LineItem"), (Names{"line_items", "(Order)"}));
    shop("has_many :line_items", method("line_items", "@lines") + total);
    EXPECT_EQ(followed("LineItem"), (Names{"(Order)"}));
    shop("has_many :line_items", method("self.line_items", "super") + method("size", "super"));
    EXPECT_EQ(followed("LineItem"), (Names{"(Order)"}));
}

// `:user` is one of the two, and the text of the class does not say which: neither is tied.
TEST_F(AssociationUsers, OfTwoClassesOfOneNameNeitherIsTied) {
    shop("belongs_to :user\n  belongs_to :clerk, class_name: \"Admin::User\"",
         method("buyer", "user.name"),
         {{"app/models/user.rb", "class User < ApplicationRecord\nend\n"},
          {"app/models/admin/user.rb",
           "module Admin\n  class User < ApplicationRecord\n  end\nend\n"}});
    EXPECT_EQ(followed("app/models/user.rb:User"), (Names{"(Order)"}));
    EXPECT_EQ(followed("app/models/admin/user.rb:User"), (Names{"(Order)"}));
}

// It names the class too: whoever names Order may use a line by that.
TEST_F(AssociationUsers, AClassThatNamesItInItsBodyUsesItItself) {
    shop("has_many :line_items\n  self.kinds = LineItem.kinds", "");
    EXPECT_EQ(followed("LineItem"), (Names{"Order", "(Order)"}));
}

TEST_F(AssociationUsers, AreNoneWhereAFieldHasADefinition) {
    load({{"shop/line.py", "class Line:\n    pass\n"},
          {"shop/order.py", "from shop.line import Line\n\n\nclass Order:\n    line: Line\n\n"
                            "    def price(self) -> Line:\n        return self.line\n"}});
    indexer::AssociationUsers associations(*snap_);
    auto uses = indexer::uses_of(*snap_, node("Line"));
    const auto before = uses;
    EXPECT_TRUE(associations.follow(node("Line"), uses).empty());
    EXPECT_EQ(uses, before);
}

// A model at the end of a chain of them: every one belongs to a user, who has them all.
TEST_F(AssociationUsers, AModelIsNotTiedToTheTestsOfAllTheOthers) {
    const auto test = [](const std::string& of, const std::string& call) {
        return "class " + of + "Test < ActiveSupport::TestCase\n  test \"it\" do\n    assert " +
               call + "\n  end\nend\n";
    };
    shop("belongs_to :user\n  has_many :line_items", method("total", "line_items.sum(&:price)"),
         {{"app/models/user.rb", "class User < ApplicationRecord\n  has_many :orders\n"
                                 "  has_many :filters\n\n  def shown\n    filters.first\n  end\n\n"
                                 "  def self.named(name)\n    find_by(name: name)\n  end\nend\n"},
          {"app/models/filter.rb", "class Filter < ApplicationRecord\n  belongs_to :user\nend\n"},
          {"test/models/filter_test.rb", test("Filter", "Filter.new")},
          {"test/models/user_test.rb", test("User", "User.new.shown")},
          {"test/models/login_test.rb", test("Login", "User.named(\"ada\")")},
          {"test/models/order_test.rb", test("Order", "Order.new.total")}});
    const auto tests_of = [&](const std::string& spec) {
        const auto at = node(spec);
        const auto near = indexer::tests_reaching(*snap_, std::span(&at, 1), 6, {}).front();
        const indexer::TestFiles files(*snap_);
        const auto far =
            indexer::tests_to_the_end(*snap_, files, std::span(&at, 1), 1000, {}).proven;
        Names ends;
        for (const auto file : far) {
            ends.insert(snap_->files()[file]->path);
        }
        EXPECT_EQ(Names(near.proven.begin(), near.proven.end()), ends) << spec;
        return ends;
    };
    EXPECT_EQ(tests_of("Filter"),
              (Names{"test/models/filter_test.rb", "test/models/user_test.rb"}));
    EXPECT_EQ(tests_of("LineItem"), (Names{"test/models/order_test.rb"}));
}

} // namespace
} // namespace ulsp::test
