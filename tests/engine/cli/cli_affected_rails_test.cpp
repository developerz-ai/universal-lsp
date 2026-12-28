// `ulsp affected` in a Rails application. Rails loads `app/` by the names of its constants, so a
// model is bounded by who writes its name; what a request or the boot runs is not, and the line on
// stderr says which of them it was.
#include "cli_fixture.hpp"

#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliAffectedRails : public CliFixture {
protected:
    void SetUp() override {
        CliFixture::SetUp();
        fs::remove_all(repo());
        const std::vector<std::pair<std::string, std::string>> files{
            {"Gemfile", "gem \"rails\"\n"},
            {"Rakefile", "require_relative \"config/application\"\n"
                         "Rails.application.load_tasks\n"},
            {"config/application.rb", "require \"rails/all\"\n\nmodule Shop\n"
                                      "  class Application < Rails::Application\n"
                                      "    config.load_defaults 7.1\n  end\nend\n"},
            {"config/environment.rb",
             "require_relative \"application\"\nRails.application.initialize!\n"},
            {"config/routes.rb", "Rails.application.routes.draw do\n"
                                 "  resources :orders, only: [:index]\nend\n"},
            {"config/initializers/money.rb", "Money.default_currency = \"EUR\"\n"},
            {"app/controllers/orders_controller.rb",
             "class OrdersController < ApplicationController\n  def index\n"
             "    @orders = Order.unpaid\n  end\nend\n"},
            {"app/models/application_record.rb", "class ApplicationRecord < ActiveRecord::Base\n"
                                                 "  self.abstract_class = true\nend\n"},
            {"app/models/order.rb", "class Order < ApplicationRecord\n"
                                    "  validates :number, presence: true\n\n"
                                    "  def self.unpaid\n    where(paid: false)\n  end\nend\n"},
            {"app/models/invoice.rb", "class Invoice < ApplicationRecord\n"
                                      "  belongs_to :customer\n\n"
                                      "  def due_total\n    total - paid\n  end\nend\n"},
            {"app/models/customer.rb", "class Customer < ApplicationRecord\n"
                                       "  has_many :invoices\n\n"
                                       "  def owed\n    invoices.sum(&:due_total)\n  end\nend\n"},
            {"app/services/billing.rb", "class Billing\n  def self.run(id)\n"
                                        "    Invoice.find(id).due_total\n  end\nend\n"},
            {"test/test_helper.rb", "require_relative \"../config/environment\"\n"
                                    "require \"rails/test_help\"\n"},
            {"test/models/invoice_test.rb", unit("Invoice", "Invoice.new(total: 6).due_total")},
            {"test/models/customer_test.rb", unit("Customer", "Customer.new.owed")},
            {"test/models/order_test.rb", unit("Order", "Order.unpaid")},
            {"test/services/billing_test.rb", unit("Billing", "Billing.run(1)")},
            {"test/integration/orders_test.rb",
             "require \"test_helper\"\n\nclass OrdersTest < ActionDispatch::IntegrationTest\n"
             "  test \"lists\" do\n    get \"/orders\"\n  end\nend\n"},
        };
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        ASSERT_EQ(run({"init"}).exit, Exit::ok);
    }

    static std::string unit(const std::string& name, const std::string& call) {
        return "require \"test_helper\"\n\nclass " + name +
               "Test < ActiveSupport::TestCase\n  test \"it\" do\n    assert " + call +
               "\n  end\nend\n";
    }
};

// Its own test, that of who writes its name, and that of who has one through an association.
TEST_F(CliAffectedRails, AModelThatNoRequestReachesSelectsItsTests) {
    const auto r = run({"affected", "app/models/invoice.rb"});
    EXPECT_EQ(r.out, "test/models/invoice_test.rb\ntest/models/customer_test.rb\n"
                     "test/services/billing_test.rb\n");
    EXPECT_EQ(r.err, "");
    EXPECT_EQ(r.exit, Exit::ok);
    EXPECT_EQ(run({"affected", "app/services/billing.rb"}).out, "test/services/billing_test.rb\n");
}

TEST_F(CliAffectedRails, WhatARequestOrTheBootRunsSelectsEveryTestAndSaysWhy) {
    const std::string every = "test/integration/orders_test.rb\ntest/models/customer_test.rb\n"
                              "test/models/invoice_test.rb\ntest/models/order_test.rb\n"
                              "test/services/billing_test.rb\n";
    const std::string starts = ", which a request, a process or a framework may start";
    const std::vector<std::pair<std::string, std::string>> cases{
        {"app/models/order.rb",
         "the change reaches route GET /orders (config/routes.rb:2)" + starts},
        {"app/controllers/orders_controller.rb",
         "the change reaches route GET /orders (config/routes.rb:2)" + starts},
        {"config/routes.rb", "the change reaches route GET /orders (config/routes.rb:2)" + starts},
        {"config/initializers/money.rb",
         "nothing indexed uses the changed file (config/initializers/money.rb)"},
    };
    for (const auto& [changed, reason] : cases) {
        const auto r = run({"affected", changed});
        const std::string proven =
            changed == "app/models/order.rb" ? "test/models/order_test.rb\n" : "";
        std::string others = every;
        others.erase(others.find(proven), proven.size());
        EXPECT_EQ(r.out, proven + others) << changed;
        EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: " + reason))
            << changed << ": " << r.err;
        EXPECT_EQ(r.exit, Exit::ok) << changed;
    }
}

// `Legacy::Invoice` is another class, and no use of `Invoice` is one of it: who names the model, by
// its constant or in an association, is proven, and so are the tests that they lead to.
TEST_F(CliAffectedRails, WhoNamesAModelIsProvenWhateverElseIsCalledSo) {
    spit(repo() / "app/services/legacy/invoice.rb", "module Legacy\n  class Invoice\n  end\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto impact =
        run({"impact", "app/models/invoice.rb:Invoice", "--depth", "1", "--json"}).json();
    std::string named;
    for (const auto& each : impact.root().require("data").require("dependents").elements()) {
        named += std::string(each.require("name").as_string()) + " " +
                 std::string(each.require("via").as_string()) + "\n";
    }
    EXPECT_EQ(named, "Customer type_of\nCustomer::owed type_of\nBilling::run references\n"
                     "InvoiceTest::it instantiates\n");
    const auto summary = impact.root().require("summary").as_string();
    EXPECT_EQ(summary.find("uncertain"), std::string_view::npos) << summary;
    const auto affected = run({"affected", "app/models/invoice.rb", "--json"}).json();
    std::string sure;
    for (const auto& each : affected.root().require("data").require("sure").elements()) {
        sure += std::string(each.as_string()) + "\n";
    }
    EXPECT_EQ(sure, "test/models/invoice_test.rb\ntest/models/customer_test.rb\n"
                    "test/services/billing_test.rb\n");
}

// Customer has invoices, so it was proven that a change of Invoice reaches whoever names Customer,
// and of any model whoever names any other: 573 of 1814 tests, for each model of chatwoot. A test
// that does may break, by `customer.invoices`: the whole list has it, and `--sure` says so.
TEST_F(CliAffectedRails, WhoOnlyNamesAModelThatHasAnotherIsNotProvenToUseThat) {
    spit(repo() / "app/services/greeting.rb",
         "class Greeting\n  def self.for(id)\n    Customer.find(id).name\n  end\nend\n");
    spit(repo() / "test/services/greeting_test.rb", unit("Greeting", "Greeting.for(1)"));
    spit(repo() / "test/models/name_test.rb", unit("Name", "Customer.new.name"));
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const std::string proven = "test/models/invoice_test.rb\ntest/models/customer_test.rb\n"
                               "test/services/billing_test.rb\n";
    const auto sure = run({"affected", "app/models/invoice.rb", "--sure"});
    EXPECT_EQ(sure.out, proven);
    EXPECT_EQ(sure.err, "ulsp: a test may break that no proven edge ties to the change: the list "
                        "without --sure has 5\n"
                        "ulsp: only an association ties Customer to the change: a test that names "
                        "it is not listed for that\n");
    const auto whole = run({"affected", "app/models/invoice.rb"});
    EXPECT_EQ(whole.out, proven + "test/models/name_test.rb\ntest/services/greeting_test.rb\n");
    EXPECT_EQ(whole.err, "") << "that leaves nothing out";
    const auto affected = run({"affected", "app/models/invoice.rb", "--json"}).json();
    const auto holders = affected.root().require("data").require("by_association").elements();
    ASSERT_EQ(holders.size(), 1U);
    EXPECT_EQ(holders[0].require("name").as_string(), "Customer");

    const auto impact =
        run({"impact", "app/models/invoice.rb:Invoice", "--depth", "3", "--json"}).json();
    const auto summary = impact.root().require("summary").as_string();
    EXPECT_NE(summary.find("tests: 3 proven, 1 possible, +2 uncertain"), std::string_view::npos)
        << summary;
    for (const auto& each : impact.root().require("data").require("dependents").elements()) {
        EXPECT_EQ(each.require("name").as_string().find("Greeting"), std::string_view::npos);
    }

    spit(repo() / "app/models/shop.rb",
         "class Shop < ApplicationRecord\n  has_many :invoices\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto two = run({"affected", "app/models/invoice.rb", "--sure"});
    EXPECT_EQ(two.out, proven);
    EXPECT_NE(two.err.find("ties Customer and 1 other class to the change: a test that names one "),
              std::string::npos)
        << two.err;
}

// Whoever names Customer uses it, once the class itself uses an invoice.
TEST_F(CliAffectedRails, AModelThatUsesWhatItHasIsTiedAsAnyOtherClass) {
    spit(repo() / "app/models/customer.rb",
         "class Customer < ApplicationRecord\n  has_many :invoices\n"
         "  self.states = Invoice.states\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"affected", "app/models/invoice.rb", "--sure"});
    EXPECT_NE(r.out.find("test/models/customer_test.rb\n"), std::string::npos) << r.out;
    EXPECT_EQ(r.err.find("association"), std::string::npos) << r.err;
}

// The specs name no class: a factory makes the model for them, and others with it.
TEST_F(CliAffectedRails, ASpecIsTiedToWhatItsFactoriesMake) {
    const auto spec = [](const std::string& make) {
        return "describe \"it\" do\n  let(:made) { " + make +
               " }\n\n  it(\"is\") { expect(made).to be_valid }\nend\n";
    };
    spit(repo() / "spec/factories.rb",
         "FactoryBot.define do\n  factory :invoice, aliases: [:bill] do\n    total { 6 }\n"
         "    factory :late_invoice\n  end\n  factory :customer do\n    bill\n  end\n"
         "  factory :order\nend\n");
    spit(repo() / "spec/bill_spec.rb", spec("create(:bill)"));
    spit(repo() / "spec/customer_spec.rb", spec("create(:customer)"));
    spit(repo() / "spec/late_spec.rb", spec("build_list(:late_invoice, 2)"));
    spit(repo() / "spec/order_spec.rb", spec("create(:order)"));
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto sure = run({"affected", "app/models/invoice.rb", "--sure"}).out;
    for (const std::string of : {"bill", "customer", "late"}) {
        EXPECT_NE(sure.find("spec/" + of + "_spec.rb\n"), std::string::npos) << sure;
    }
    EXPECT_EQ(sure.find("spec/order_spec.rb"), std::string::npos) << sure;
    // Who only has the word is a test of nothing here, and code of the program names no factory.
    spit(repo() / "app/services/greeting.rb",
         "class Greeting\n  def self.for(params)\n    params[:invoice]\n  end\nend\n");
    spit(repo() / "test/services/greeting_test.rb", unit("Greeting", "Greeting.for({})"));
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto whole = run({"affected", "app/models/invoice.rb"});
    EXPECT_EQ(whole.err, "");
    for (const std::string other : {"spec/order_spec.rb", "test/services/greeting_test.rb"}) {
        EXPECT_EQ(whole.out.find(other), std::string::npos) << whole.out;
    }
}

// With a second class of that name, in a pack of the application, nobody can say which of them the
// route is for.
TEST_F(CliAffectedRails, ARouteThatMayNameEitherOfTwoActionsIsAGuess) {
    spit(repo() / "shop/package.yml", "enforce_dependencies: true\n");
    spit(repo() / "shop/app/controllers/orders_controller.rb",
         "class OrdersController < ApplicationController\n  def index\n    head :ok\n  end\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"affected", "app/controllers/orders_controller.rb"});
    EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: the change may reach route "
                                  "GET /orders (config/routes.rb:2) by a guessed use of "
                                  "`OrdersController::index`"))
        << r.err;
}

} // namespace
} // namespace ulsp::test
