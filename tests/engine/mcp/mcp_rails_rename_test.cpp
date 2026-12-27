// A rename of a model leaves `belongs_to :customer` naming nothing, for no line there spells
// `Customer`: the answer said "1 edit in 1 file planned", and `apply` wrote it. The edge is proven,
// so the rename stops at it, as an editor's does (indexer::says_otherwise).
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <utility>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

class EngineMcpRailsRename : public ulsp::test::McpFixture {
protected:
    void model(const std::string& name, const std::string& body) {
        spit(repo() / "app/models" / (name + ".rb"), body);
    }

    void SetUp() override {
        model("application_record", "class ApplicationRecord < ActiveRecord::Base\nend\n");
        model("customer", kCustomer);
        model("invoice", kInvoice);
        model("shop", kShop);
        model("order", kOrder);
        spit(repo() / "lib/port.rb", kPort);
        start();
    }

    static constexpr auto kCustomer = "class Customer < ApplicationRecord\n  def pay\n  end\nend\n";
    static constexpr auto kInvoice = "class Invoice < ApplicationRecord\n"
                                     "  belongs_to :customer\nend\n";
    static constexpr auto kShop = "class Shop < ApplicationRecord\n  has_many :customers\nend\n";
    static constexpr auto kOrder = "class Order < ApplicationRecord\n"
                                   "  belongs_to :buyer, class_name: \"Customer\"\nend\n";
    static constexpr auto kPort = "class Port\n  def step(n)\n    n\n  end\nend\n\n"
                                  "class Fake < Port\n  def step(n)\n    super\n  end\nend\n";
    static constexpr auto kArgs = R"("handle":"app/models/customer.rb:Customer",)"
                                  R"("new_name":"Client")";
};

TEST_F(EngineMcpRailsRename, AnAssociationStopsItUntilItIsKept) {
    const auto preview = call("rename", std::string("{") + kArgs + "}");
    EXPECT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
    EXPECT_NE(preview.text.find("2 uses name it in another spelling, so apply is refused"),
              std::string::npos)
        << preview.text;
    // The string that spells the name is no such place: it is written.
    EXPECT_NE(preview.text.find("class_name: \"Client\""), std::string::npos) << preview.text;

    // Not even allow_heuristic: that says a guess is right, and this is none.
    for (const std::string more :
         {"", R"(,"allow_heuristic":true)", R"(,"keep":["app/models/shop.rb:2"])"}) {
        const auto r = call("rename", std::string("{") + kArgs + R"(,"apply":true)" + more + "}");
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("app/models/invoice.rb:2  belongs_to :customer"), std::string::npos)
            << r.text;
        EXPECT_EQ(r.text.find("app/models/shop.rb:2  has_many :customers") == std::string::npos,
                  more.find("keep") != std::string::npos)
            << r.text;
        EXPECT_EQ(slurp(repo() / "app/models/customer.rb"), kCustomer) << r.text;
        EXPECT_EQ(slurp(repo() / "app/models/order.rb"), kOrder) << r.text;
    }
}

TEST_F(EngineMcpRailsRename, AnEnqueueTokenIsNeverAnEdit) {
    const std::string job = "class Job\n  def perform = 1\nend\n";
    const std::string use = "require_relative 'job'\nJob.perform_later\n";
    write_file("lib/job.rb", job);
    write_file("lib/run.rb", use);
    warm();
    for (const std::string more :
         {"", R"(,"apply":true)", R"(,"apply":true,"allow_heuristic":true)",
          R"(,"apply":true,"keep":["lib/run.rb:2"])",
          R"(,"apply":true,"allow_heuristic":true,"keep":["lib/run.rb"] )"}) {
        const auto r =
            call("rename", R"({"handle":"lib/job.rb:Job#perform","new_name":"work")" + more + "}");
        EXPECT_TRUE(r.text.starts_with(more.empty() ? "status: preview\n" : "status: refused\n"))
            << r.text;
        EXPECT_NE(r.text.find("another spelling"), std::string::npos) << r.text;
        EXPECT_EQ(slurp(repo() / "lib/job.rb"), job);
        EXPECT_EQ(slurp(repo() / "lib/run.rb"), use);
    }
}

TEST_F(EngineMcpRailsRename, AnUnexplainedEnqueueCannotBeKeptToBypassRefusal) {
    const std::string job = "class Job\n  def perform = 1\nend\n";
    const std::string use = "def run(job)\n  job.perform_later\nend\n";
    write_file("lib/job.rb", job);
    write_file("lib/run.rb", use);
    warm();
    const auto r =
        call("rename", R"({"handle":"lib/job.rb:Job#perform","new_name":"work",)"
                       R"("apply":true,"allow_heuristic":true,"keep":["lib/run.rb:2"]})");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("another spelling"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "lib/job.rb"), job);
    EXPECT_EQ(slurp(repo() / "lib/run.rb"), use);
}

// The call it offers goes on: allow_heuristic, which it offered, is refused all the same.
TEST_F(EngineMcpRailsRename, WhatItOffersNextIsNotRefusedAgain) {
    for (const std::string more : {"", R"(,"allow_heuristic":true)", R"(,"apply":true)"}) {
        const auto r = call("rename", std::string("{") + kArgs + more + "}");
        const auto next = r.next();
        ASSERT_EQ(next.size(), 1U) << r.text;
        EXPECT_NE(next.front().arguments.find(
                      R"("keep":["app/models/invoice.rb:2","app/models/shop.rb:2"])"),
                  std::string::npos)
            << r.text;
        const auto kept = call(next.front().tool, next.front().arguments);
        EXPECT_TRUE(kept.text.starts_with("status: preview\n")) << kept.text;
        EXPECT_EQ(kept.text.find("apply is refused"), std::string::npos) << kept.text;
    }
}

TEST_F(EngineMcpRailsRename, KeptItGoesOnAndNamesTheFileToMove) {
    const auto r = call("rename", std::string("{") + kArgs +
                                      R"(,"apply":true,"keep":["app/models/invoice.rb:2",)"
                                      R"("app/models/shop.rb:2"]})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(r.text.find("its file is found by its name: rename app/models/customer.rb"),
              std::string::npos)
        << r.text;
    EXPECT_EQ(slurp(repo() / "app/models/customer.rb"),
              "class Client < ApplicationRecord\n  def pay\n  end\nend\n");
    EXPECT_EQ(slurp(repo() / "app/models/order.rb"),
              "class Order < ApplicationRecord\n"
              "  belongs_to :buyer, class_name: \"Client\"\nend\n");
    EXPECT_EQ(slurp(repo() / "app/models/invoice.rb"), kInvoice);
    EXPECT_EQ(slurp(repo() / "app/models/shop.rb"), kShop);
}

// Counter-example: a bare `super` spells no name either, and runs what is renamed with its method.
TEST_F(EngineMcpRailsRename, ABareSuperGoesAlongByItself) {
    const auto r =
        call("rename", R"({"handle":"lib/port.rb:Port#step","new_name":"pace","apply":true})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(r.text.find("its file is found by its name"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "lib/port.rb"),
              "class Port\n  def pace(n)\n    n\n  end\nend\n\n"
              "class Fake < Port\n  def pace(n)\n    super\n  end\nend\n");
}

} // namespace
