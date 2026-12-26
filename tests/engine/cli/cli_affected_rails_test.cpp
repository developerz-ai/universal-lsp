// `ulsp affected` in a Rails application. Rails loads `app/` by the names of its constants, so a
// model is bounded by who writes its name; what a request or the boot runs is not, and the line on
// stderr says which of them it was.
#include "cli_fixture.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliAffectedRails : public CliFixture {
protected:
    void index_rails_app() {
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

    struct ScopeCase {
        std::string suite;
        std::string fixture;
    };

    void expect_fixture_scopes(const std::vector<ScopeCase>& cases) {
        fs::remove_all(repo());
        spit(repo() / "other/test/decoy_test.rb", unit("OtherProject", "1"));
        for (std::size_t i = 0; i < cases.size(); ++i) {
            const auto& [suite, fixture] = cases[i];
            const auto id = std::to_string(i);
            const auto seed = "FixtureSeed" + id;
            spit(repo() / ("lib/seed_" + id + ".rb"),
                 "class " + seed + "\n  def self.value = 1\nend\n");
            spit(repo() / suite / fixture,
                 "def fixture_value_" + id + "\n  " + seed + ".value\nend\n");
            spit(repo() / suite / "case_test.rb", unit("Scoped" + id, "1"));
            spit(repo() / suite / "test_foreign.py", "def test_foreign():\n    assert True\n");
            spit(repo() / (suite + "_extra") / "decoy_test.rb", unit("Prefix" + id, "1"));
            spit(repo() / ("outside/seed_" + id + "_test.rb"), unit("Seed" + id, seed + ".value"));
        }
        // A test in the enclosing suite must not be selected by a fixture in the inner suite.
        spit(repo() / "shop/test/parent_test.rb", unit("Parent", "1"));
        spit(repo() / "shop/test/nested/Gemfile", "gem \"rspec\"\n");
        spit(repo() / "shop/test/embedded/Gemfile", "gem \"rspec\"\n");
        spit(repo() / "shop/test/embedded/test/nested_test.rb", unit("Embedded", "1"));
        spit(repo() / "shop/test/embedded/spec/order_spec.rb",
             "describe 'embedded' do\n  it('works') {}\nend\n");
        ASSERT_EQ(run({"init"}).exit, Exit::ok);

        for (std::size_t i = 0; i < cases.size(); ++i) {
            const auto& [suite, fixture] = cases[i];
            const auto id = std::to_string(i);
            const auto path = suite + "/" + fixture;
            std::vector<std::string> selected{path, suite + "/case_test.rb"};
            if (suite == "shop/test") {
                selected.emplace_back("shop/test/parent_test.rb");
            }
            expect_scoped_fixture(path, selected);
            selected.emplace_back("outside/seed_" + id + "_test.rb");
            expect_scoped_fixture("lib/seed_" + id + ".rb", selected);
        }
    }

    void expect_scoped_fixture(const std::string& changed, std::vector<std::string> expected) {
        SCOPED_TRACE(changed);
        std::ranges::sort(expected);
        const auto r = run({"affected", changed, "--json"});
        ASSERT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_EQ(r.err, "");
        const auto doc = r.json();
        const auto data = doc.root().require("data");
        EXPECT_EQ(paths(data), expected);
        EXPECT_FALSE(data.require("all").as_bool()) << r.out;
        EXPECT_TRUE(data.require("doubts").elements().empty()) << r.out;
    }

    static std::vector<std::string> paths(const rpc::JsonValue& data) {
        std::vector<std::string> out;
        for (const auto& value : data.require("paths").elements()) {
            out.emplace_back(value.as_string());
        }
        return out;
    }
};

// Its own test, that of who writes its name, and that of who has one through an association.
TEST_F(CliAffectedRails, AModelThatNoRequestReachesSelectsItsTests) {
    ASSERT_NO_FATAL_FAILURE(index_rails_app());
    const auto r = run({"affected", "app/models/invoice.rb"});
    EXPECT_EQ(r.out, "test/models/customer_test.rb\ntest/models/invoice_test.rb\n"
                     "test/services/billing_test.rb\n");
    EXPECT_EQ(r.err, "");
    EXPECT_EQ(r.exit, Exit::ok);
    EXPECT_EQ(run({"affected", "app/services/billing.rb"}).out, "test/services/billing_test.rb\n");
}

TEST_F(CliAffectedRails, WhatARequestOrTheBootRunsSelectsEveryTestAndSaysWhy) {
    ASSERT_NO_FATAL_FAILURE(index_rails_app());
    const std::string every = "test/integration/orders_test.rb\ntest/models/customer_test.rb\n"
                              "test/models/invoice_test.rb\ntest/models/order_test.rb\n"
                              "test/services/billing_test.rb\ntest/test_helper.rb\n";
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
        EXPECT_EQ(r.out, every) << changed;
        EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: " + reason))
            << changed << ": " << r.err;
        EXPECT_EQ(r.exit, Exit::ok) << changed;
    }
}

// With a second class of that name nobody can say which of them the route is for.
TEST_F(CliAffectedRails, ARouteThatMayNameEitherOfTwoActionsIsAGuess) {
    ASSERT_NO_FATAL_FAILURE(index_rails_app());
    spit(repo() / "shop/app/controllers/orders_controller.rb",
         "class OrdersController < ApplicationController\n  def index\n    head :ok\n  end\nend\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto r = run({"affected", "app/controllers/orders_controller.rb"});
    EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: the change may reach route "
                                  "GET /orders (config/routes.rb:2) by a guessed use of "
                                  "`OrdersController::index`"))
        << r.err;
}

// Helpers remain runnable code files. Fixtures add a suite, never a whole workspace.
TEST_F(CliAffectedRails, FixturesAddRootSuitesOrTheClosestNestedSuite) {
    // The nested suite belongs to its own project, unlike a plain test/ subfolder.
    expect_fixture_scopes({{"test", "factories.rb"},
                           {"spec", "support/session.rb"},
                           {"shop/test/nested/spec", "spec_helper.rb"}});
}

TEST_F(CliAffectedRails, FixturesInNestedProjectsKeepTheProjectPrefixAndWalkHits) {
    expect_fixture_scopes({{"shop/test", "factories/orders.rb"},
                           {"shop/spec", "support/session.rb"},
                           {"other/spec", "spec_helper.rb"}});
}

TEST_F(CliAffectedRails, AMatchingFixtureWithoutASuiteAnchorKeepsTheFallback) {
    fs::remove_all(repo());
    spit(repo() / "spec_helper.rb", "def root_fixture_value\n  1\nend\n");
    spit(repo() / "tests/support/unanchored.rb", "def unanchored_value\n  1\nend\n");
    spit(repo() / "test/one_test.rb", unit("Root", "1"));
    spit(repo() / "shop/spec/other_spec.rb", "describe 'shop' do\n  it('works') {}\nend\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    for (const auto changed : {"tests/support/unanchored.rb", "spec_helper.rb"}) {
        SCOPED_TRACE(changed);
        const auto r = run({"affected", changed, "--json"});
        ASSERT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_TRUE(r.err.starts_with("ulsp: every test file is listed: ")) << r.err;
        const auto doc = r.json();
        const auto data = doc.root().require("data");
        EXPECT_EQ(paths(data),
                  (std::vector<std::string>{"shop/spec/other_spec.rb", "test/one_test.rb",
                                            "tests/support/unanchored.rb"}));
        EXPECT_TRUE(data.require("all").as_bool());
        const auto doubts = data.require("doubts").elements();
        ASSERT_EQ(doubts.size(), 1U);
        EXPECT_EQ(doubts[0].require("why").as_string(), "test_support");
    }
}

TEST_F(CliAffectedRails, PlainTestSubfoldersDoNotPartitionFixtureScopes) {
    fs::remove_all(repo());
    spit(repo() / "spec/support/auth.rb", "def auth_value = 1\n");
    spit(repo() / "spec/support/test/x.rb", "def nested_value = 1\n");
    spit(repo() / "spec/models/test/result_spec.rb",
         "describe 'result' do\n  it('works') {}\nend\n");
    spit(repo() / "spec/plain_spec.rb", "describe 'plain' do\n  it('works') {}\nend\n");
    spit(repo() / "spec/embedded/Gemfile", "gem 'rspec'\n");
    spit(repo() / "spec/embedded/spec/inner_spec.rb",
         "describe 'inner' do\n  it('works') {}\nend\n");
    spit(repo() / "test/other_test.rb", unit("Other", "1"));
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    for (const auto changed : {"spec/support/auth.rb", "spec/support/test/x.rb"}) {
        expect_scoped_fixture(changed, {"spec/models/test/result_spec.rb", "spec/plain_spec.rb",
                                        "spec/support/auth.rb", "spec/support/test/x.rb"});
    }
}

TEST_F(CliAffectedRails, ApplicationSupportDirectoriesAreNotTestSupport) {
    fs::remove_all(repo());
    spit(repo() / "app/controllers/support/tickets_controller.rb", "def index = 1\n");
    spit(repo() / "lib/support/empty.rb", "# no definitions\n");
    spit(repo() / "test/one_test.rb", unit("One", "1"));
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    for (const auto& [changed, why] : std::vector<std::pair<std::string, std::string>>{
             {"app/controllers/support/tickets_controller.rb", "entry_point"},
             {"lib/support/empty.rb", "unused_file"}}) {
        SCOPED_TRACE(changed);
        const auto r = run({"affected", changed, "--json"});
        ASSERT_EQ(r.exit, Exit::ok) << r.err;
        const auto doc = r.json();
        const auto doubts = doc.root().require("data").require("doubts").elements();
        ASSERT_EQ(doubts.size(), 1U) << r.out;
        EXPECT_EQ(doubts[0].require("why").as_string(), why);
        EXPECT_EQ(r.err.find("which a test framework loads"), std::string::npos) << r.err;
    }
}

} // namespace
} // namespace ulsp::test
