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

constexpr auto every = "test/integration/orders_test.rb\ntest/models/customer_test.rb\n"
                       "test/models/invoice_test.rb\ntest/models/order_test.rb\n"
                       "test/services/billing_test.rb\ntest/test_helper.rb\n";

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
            {"docs/order_test.md", "Order.unpaid and OrderReport.rows\n"},
            {"app/services/order_probe.rb", "def order_probe\n  Order.unpaid\nend\n"},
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
    EXPECT_EQ(r.out, "test/models/customer_test.rb\ntest/models/invoice_test.rb\n"
                     "test/services/billing_test.rb\n");
    EXPECT_EQ(r.err, "");
    EXPECT_EQ(r.exit, Exit::ok);
    EXPECT_EQ(run({"affected", "app/services/billing.rb"}).out, "test/services/billing_test.rb\n");
}

TEST_F(CliAffectedRails, AModelReachedByARequestStillSelectsOnlyKnownTests) {
    const auto r = run({"affected", "app/models/order.rb"});
    const auto answer = run({"affected", "app/models/order.rb", "--json"});
    SCOPED_TRACE(r.err + answer.out);
    EXPECT_EQ(r.exit, Exit::ok);
    EXPECT_EQ(r.out, "test/models/order_test.rb\n");
    EXPECT_NE(r.err.find("GET /orders (config/routes.rb:2)"), std::string::npos);
    EXPECT_NE(r.err.find("request tests cannot be tied to it"), std::string::npos);
    EXPECT_EQ(r.err.find("every test file is listed"), std::string::npos);
    EXPECT_EQ(answer.exit, Exit::ok);
    const auto json = answer.json();
    const auto data = json.root().require("data");
    EXPECT_FALSE(data.require("all").as_bool());
    const auto paths = data.require("paths").elements();
    ASSERT_EQ(paths.size(), 1U);
    EXPECT_EQ(paths[0].as_string(), "test/models/order_test.rb");
    const auto unexplained = data.require("unexplained").elements();
    ASSERT_EQ(unexplained.size(), 1U);
    EXPECT_EQ(unexplained[0].require("why").as_string(), "entry_point");
    EXPECT_EQ(unexplained[0].require("name").as_string(), "GET /orders");
    EXPECT_EQ(unexplained[0].require("path").as_string(), "config/routes.rb");
    EXPECT_TRUE(unexplained[0].require("proven").as_bool());
    EXPECT_TRUE(data.require("doubts").elements().empty());
}

TEST_F(CliAffectedRails, ReachedRoutesDoNotStopTransitiveConstantUsersOrDiffInputs) {
    spit(repo() / "app/services/order_batch.rb",
         "class OrderBatch\n  def self.pending\n    Order.unpaid\n  end\nend\n");
    spit(repo() / "app/services/order_report.rb",
         "class OrderReport\n  def self.rows\n    OrderBatch.pending\n  end\nend\n");
    spit(repo() / "test/services/order_report_test.rb", unit("OrderReport", "OrderReport.rows"));
    spit(repo() / "test/models/direct_order_test.rb", unit("DirectOrder", "Order.new"));
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const std::string expected = "test/models/direct_order_test.rb\ntest/models/order_test.rb\n"
                                 "test/services/order_report_test.rb\n";
    const auto r = run({"affected", "app/models/order.rb"});
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_EQ(r.out, expected) << r.err;
    EXPECT_EQ(r.err.find("every test file is listed"), std::string::npos);
    const auto diff = run({"affected", "--diff", "-"},
                          "--- a/app/models/order.rb\n+++ b/app/models/order.rb\n"
                          "@@ -5,1 +5,1 @@\n-    where(paid: true)\n+    where(paid: false)\n");
    EXPECT_EQ(diff.exit, Exit::ok) << diff.err;
    EXPECT_EQ(diff.out, expected) << diff.err;
}

TEST_F(CliAffectedRails, SeveralModelsStayBoundedButMixedChangesKeepFallback) {
    const auto models = run({"affected", "app/models/order.rb", "app/models/invoice.rb"});
    SCOPED_TRACE(models.err);
    EXPECT_EQ(models.exit, Exit::ok);
    EXPECT_EQ(models.out, "test/models/customer_test.rb\ntest/models/invoice_test.rb\n"
                          "test/models/order_test.rb\ntest/services/billing_test.rb\n");
    EXPECT_EQ(models.err.find("every test file is listed"), std::string::npos);
    for (const std::string other :
         {"config/routes.rb", "config/initializers/money.rb", "app/models/unknown.rb"}) {
        const auto r = run({"affected", "app/models/order.rb", other});
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.out, every) << other;
        EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: ")) << r.err;
    }
}

TEST_F(CliAffectedRails, NestedProjectModelPathsAlsoKeepRouteDiagnosticsBounded) {
    fs::create_directories(repo() / "shop");
    fs::rename(repo() / "app", repo() / "shop/app");
    fs::rename(repo() / "config", repo() / "shop/config");
    fs::rename(repo() / "test", repo() / "shop/test");
    fs::rename(repo() / "Gemfile", repo() / "shop/Gemfile");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"affected", "shop/app/models/order.rb"});
    SCOPED_TRACE(r.err);
    EXPECT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_EQ(r.out, "shop/test/models/order_test.rb\n");
    EXPECT_NE(r.err.find("GET /orders"), std::string::npos);
    EXPECT_EQ(r.err.find("every test file is listed"), std::string::npos);
}

TEST_F(CliAffectedRails, WhatARequestOrTheBootRunsSelectsEveryTestAndSaysWhy) {
    const std::string starts = ", which a request, a process or a framework may start";
    const std::vector<std::pair<std::string, std::string>> cases{
        {"app/controllers/orders_controller.rb",
         "the change reaches route GET /orders (config/routes.rb:2)" + starts},
        {"config/routes.rb", "the change reaches route GET /orders (config/routes.rb:2)" + starts},
        {"config/initializers/money.rb",
         "nothing indexed uses the changed file (config/initializers/money.rb)"},
    };
    for (const auto& [changed, reason] : cases) {
        const auto r = run({"affected", changed});
        const auto answer = run({"affected", changed, "--json"});
        SCOPED_TRACE(changed + ": " + r.err + answer.out);
        EXPECT_EQ(r.out, every);
        EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: " + reason));
        EXPECT_EQ(r.exit, Exit::ok);
        EXPECT_EQ(answer.exit, Exit::ok);
        const auto json = answer.json();
        const auto data = json.root().require("data");
        EXPECT_TRUE(data.require("all").as_bool());
        EXPECT_TRUE(data.require("unexplained").elements().empty());
        const auto doubts = data.require("doubts").elements();
        ASSERT_FALSE(doubts.empty());
        const bool boot = changed == "config/initializers/money.rb";
        EXPECT_EQ(doubts[0].require("why").as_string(), boot ? "unused_file" : "entry_point");
        EXPECT_EQ(doubts[0].require("path").as_string(), boot ? changed : "config/routes.rb");
        if (!boot) {
            EXPECT_EQ(doubts[0].require("name").as_string(), "GET /orders");
        }
    }
}

TEST_F(CliAffectedRails, ARouteDoesNotCoverAnIndependentStartInItsControllerFile) {
    spit(repo() / "app/controllers/orders_controller.rb",
         "class OrdersController < ApplicationController\n  def index\n"
         "    @orders = Order.unpaid\n  end\nend\n"
         "class AlternateController < ApplicationController\n  def show\n"
         "    @orders = Order.unpaid\n  end\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"affected", "app/models/order.rb"});
    const auto answer = run({"affected", "app/models/order.rb", "--json"});
    SCOPED_TRACE(r.err + answer.out);
    EXPECT_EQ(r.exit, Exit::ok);
    EXPECT_EQ(r.out, every);
    EXPECT_NE(r.err.find("request tests cannot be tied to it"), std::string::npos);
    EXPECT_EQ(r.err.find("only known test dependencies are selected"), std::string::npos);
    EXPECT_EQ(answer.exit, Exit::ok);
    const auto json = answer.json();
    const auto data = json.root().require("data");
    EXPECT_TRUE(data.require("all").as_bool());
    const auto doubts = data.require("doubts").elements();
    ASSERT_EQ(doubts.size(), 1U);
    EXPECT_EQ(doubts[0].require("name").as_string(), "AlternateController");
    EXPECT_EQ(doubts[0].require("why").as_string(), "entry_point");
    const auto unexplained = data.require("unexplained").elements();
    ASSERT_EQ(unexplained.size(), 1U);
    EXPECT_EQ(unexplained[0].require("name").as_string(), "GET /orders");
}

// With a second class of that name nobody can say which of them the route is for.
TEST_F(CliAffectedRails, ARouteThatMayNameEitherOfTwoActionsIsAGuess) {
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
