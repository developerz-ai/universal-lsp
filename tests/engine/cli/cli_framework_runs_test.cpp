// What a shell reads of a job that is only ever enqueued: who runs its `perform`, that it is not
// unused, and which controller and tests a change of it reaches (plugin.lua `runs`).
#include "cli_fixture.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliFrameworkRuns : public CliFixture {
protected:
    void SetUp() override {
        CliFixture::SetUp();
        fs::remove_all(repo());
        const std::vector<std::pair<std::string, std::string>> files{
            {"Gemfile", "gem \"rails\"\n"},
            {"config/application.rb", "require \"rails/all\"\n\nmodule Shop\n"
                                      "  class Application < Rails::Application\n  end\nend\n"},
            {"lib/jobs/sync_job.rb",
             "class SyncJob < ActiveJob::Base\n  def perform(id)\n    id\n  end\n\n"
             "  def spare\n  end\nend\n"},
            {"lib/jobs/mail_job.rb",
             "class MailJob < ActiveJob::Base\n  def perform(id)\n    id\n  end\nend\n"},
            {"lib/jobs/lost_job.rb",
             "class LostJob < ActiveJob::Base\n  def perform(id)\n    id\n  end\nend\n"},
            {"lib/scheduler.rb", "class Scheduler\n  def schedule(id)\n"
                                 "    SyncJob.perform_later(id)\n"
                                 "    MailJob.perform_later(id)\n"
                                 "    SyncJob.set(wait: 5).perform_later(id)\n  end\nend\n"},
            {"app/controllers/carts_controller.rb",
             "class CartsController < ActionController::Base\n  def create\n"
             "    SyncJob.perform_later(params[:id])\n  end\nend\n"},
            {"test/controllers/carts_controller_test.rb",
             "require \"test_helper\"\n\nclass CartsControllerTest < ActiveSupport::TestCase\n"
             "  test \"it\" do\n    CartsController.new.create\n  end\nend\n"},
            {"test/lib/scheduler_test.rb",
             "require \"test_helper\"\n\nclass SchedulerTest < ActiveSupport::TestCase\n"
             "  test \"it\" do\n    Scheduler.new.schedule(1)\n  end\nend\n"},
            {"test/lib/other_test.rb",
             "require \"test_helper\"\n\nclass OtherTest < ActiveSupport::TestCase\n"
             "  test \"it\" do\n    assert true\n  end\nend\n"},
        };
        for (const auto& [path, text] : files) {
            spit(repo() / path, text);
        }
        ASSERT_EQ(run({"init"}).exit, Exit::ok);
    }

    /// `Scheduler::schedule 3 5` for each caller that `relations` lists of `method`.
    std::vector<std::string> callers(std::string_view method) {
        const auto r = run({"relations", method, "--json"});
        EXPECT_EQ(r.exit, Exit::ok) << r.err;
        const auto doc = r.json();
        const auto data = doc.root().require("data");
        EXPECT_EQ(data.require("uncertain_incoming").as_uint32(), 0U) << r.out;
        std::vector<std::string> out;
        for (const auto& caller : data.require("callers").elements()) {
            EXPECT_EQ(caller.require("edge").as_string(), "calls");
            std::string line = std::string(caller.require("name").as_string());
            for (const auto& use : caller.require("use_lines").elements()) {
                line += " " + std::to_string(use.as_uint32());
            }
            out.push_back(line);
        }
        std::ranges::sort(out);
        return out;
    }
};

TEST_F(CliFrameworkRuns, WhoEnqueuesAJobCallsIt) {
    EXPECT_EQ(callers("SyncJob#perform"),
              (std::vector<std::string>{"CartsController::create 3", "Scheduler::schedule 3 5"}));
    EXPECT_EQ(callers("MailJob#perform"), (std::vector<std::string>{"Scheduler::schedule 4"}));
    EXPECT_EQ(callers("LostJob#perform"), std::vector<std::string>{});
}

TEST_F(CliFrameworkRuns, OnlyAJobThatNobodyEnqueuesIsUnused) {
    const auto r = run({"map", "--mode", "unreferenced", "lib/jobs"});
    ASSERT_EQ(r.exit, Exit::ok) << r.err;
    EXPECT_NE(r.out.find("LostJob"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("SyncJob::spare"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("SyncJob::perform"), std::string::npos) << r.out;
    EXPECT_EQ(r.out.find("MailJob::perform"), std::string::npos) << r.out;
}

TEST_F(CliFrameworkRuns, AChangeOfTheJobReachesWhoEnqueuesItAndTheirTests) {
    EXPECT_EQ(run({"affected", "lib/jobs/mail_job.rb"}).out, "test/lib/scheduler_test.rb\n");
    const auto r = run({"impact", "SyncJob#perform"});
    ASSERT_EQ(r.exit, Exit::ok) << r.err;
    for (const char* reached :
         {"CartsController::create", "Scheduler::schedule",
          "test/controllers/carts_controller_test.rb", "test/lib/scheduler_test.rb"}) {
        EXPECT_NE(r.out.find(reached), std::string::npos) << reached << "\n" << r.out;
    }
    EXPECT_EQ(r.out.find("other_test"), std::string::npos) << r.out;
}

} // namespace
} // namespace ulsp::test
