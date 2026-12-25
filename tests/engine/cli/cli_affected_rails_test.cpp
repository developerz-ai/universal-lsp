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
    EXPECT_EQ(named, "Customer type_of\nBilling::run references\nInvoiceTest::it instantiates\n");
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
