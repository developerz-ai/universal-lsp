// A method that a framework runs where another name is called (plugin.lua `runs`): a job's
// `perform` where `perform_later` is, Laravel's `handle` where `dispatch` is, Celery's `run` where
// `delay` is (extract/framework_runs.cpp).
#include "edges_from.hpp"

#include <gtest/gtest.h>

#include <map>
#include <ostream>
#include <string>

namespace {

using namespace ulsp::analysis;
using test::edges_from;
using Files = std::map<std::string, std::string>;

const std::string kSync = "app/jobs/sync_job.rb:SyncJob::perform";
const std::string kMail = "app/jobs/mail_job.rb:MailJob::perform";

/// An application of two jobs, whose `Cart#go` says `body`.
Files shop(const std::string& body, const Files& more = {}) {
    Files out{
        {"config/application.rb", "module Shop\n  class Application\n  end\nend\n"},
        {"app/jobs/application_job.rb", "class ApplicationJob < ActiveJob::Base\nend\n"},
        {"app/jobs/sync_job.rb", "class SyncJob < ApplicationJob\n  def perform(id)\n  end\nend\n"},
        {"app/jobs/mail_job.rb", "class MailJob < ApplicationJob\n\n  private\n\n"
                                 "  def perform(id)\n  end\nend\n"},
        {"app/models/cart.rb",
         "class Cart\n  def go(id, ids, job)\n    " + body + "\n  end\nend\n"}};
    for (const auto& [path, text] : more) {
        out[path] = text;
    }
    return out;
}

struct RunCase {
    const char* body;
    std::string expected;
};

void PrintTo(const RunCase& c, std::ostream* out) {
    *out << c.body;
}

class RubyRuns : public testing::TestWithParam<RunCase> {};

TEST_P(RubyRuns, ReachTheMethod) {
    EXPECT_EQ(edges_from(shop(GetParam().body), "Cart::go"), GetParam().expected);
}

INSTANTIATE_TEST_SUITE_P(
    OnTheClass, RubyRuns,
    testing::Values(
        RunCase{"SyncJob.perform_later(id)", kSync}, RunCase{"SyncJob.perform_now(id)", kSync},
        RunCase{"SyncJob.perform_async(id)", kSync}, RunCase{"SyncJob.perform_in(5, id)", kSync},
        RunCase{"SyncJob.perform_at(5, id)", kSync}, RunCase{"SyncJob.perform_bulk(ids)", kSync},
        RunCase{"SyncJob.perform_sync(id)", kSync}, RunCase{"SyncJob.perform_inline(id)", kSync},
        RunCase{"SyncJob.push_bulk(ids) { |i| [i] }", kSync},
        RunCase{"::SyncJob.perform_later id", kSync}, RunCase{"SyncJob&.perform_later(id)", kSync},
        RunCase{"MailJob.perform_later(id)", kMail})); // a private one runs too

INSTANTIATE_TEST_SUITE_P(
    BehindOptions, RubyRuns,
    testing::Values(RunCase{"SyncJob.set(wait: 1.hour).perform_later(id)", kSync},
                    RunCase{"SyncJob.set(queue: :x).perform_async(id)", kSync},
                    RunCase{"SyncJob.set(queue: :x).set(wait: 5).perform_later(id)", kSync},
                    RunCase{"SyncJob\n      .set(wait: 1.hour)\n      .perform_later(id)", kSync},
                    RunCase{"SyncJob.new(id).perform_now", kSync},
                    RunCase{"SyncJob.new(id).enqueue", kSync},
                    RunCase{"SyncJob.new(id).enqueue(wait: 5)", kSync},
                    // What another method of the class gives is not told.
                    RunCase{"SyncJob.other(id).perform_later(id)", kMail + "? " + kSync + "?"}));

INSTANTIATE_TEST_SUITE_P(
    OfInstances, RubyRuns,
    testing::Values(
        RunCase{"ActiveJob.perform_all_later(SyncJob.new(1), MailJob.new(2))", kMail + " " + kSync},
        RunCase{"ActiveJob.perform_all_later([SyncJob.new(1), MailJob.new(2)])",
                kMail + " " + kSync},
        RunCase{"ActiveJob.perform_all_later(ids.map { |i| SyncJob.new(i) })", kSync},
        RunCase{"ActiveJob.perform_all_later(ids.map do |i|\n      i += 1\n"
                "      SyncJob.new(i)\n    end)",
                kSync},
        RunCase{"ActiveJob.perform_all_later(ids.flat_map { |i| [SyncJob.new(i)] })", kSync},
        // `each` gives `ids`, and `tap` what it is called on: not what the block does.
        RunCase{"ActiveJob.perform_all_later(ids.each { |i| SyncJob.new(i) })",
                kMail + "? " + kSync + "?"},
        RunCase{"ActiveJob.perform_all_later(jobs.tap { MailJob.new(1) })",
                kMail + "? " + kSync + "?"},
        RunCase{"Delayed::Job.enqueue(ids.each { |i| SyncJob.new(i) })", ""},
        RunCase{"Delayed::Job.enqueue(SyncJob.new(1))", kSync},
        RunCase{"Delayed::Job.enqueue SyncJob.new(1), queue: 'x'", kSync},
        RunCase{"ActiveJob.perform_all_later(ids)", kMail + "? " + kSync + "?"}));

INSTANTIATE_TEST_SUITE_P(
    Unknown, RubyRuns,
    testing::Values(RunCase{"job.perform_later(id)", kMail + "? " + kSync + "?"},
                    RunCase{"job.class.perform_later(id)", kMail + "? " + kSync + "?"},
                    // Which class a variable holds is not told.
                    RunCase{"work = SyncJob\n    work.perform_later(id)",
                            kMail + "? " + kSync + "?"},
                    RunCase{"work = SyncJob.new(id)\n    work.perform_now", kSync},
                    // Others have such a method too: no guess at jobs.
                    RunCase{"job.enqueue(id)", ""}, RunCase{"enqueue(id)", ""},
                    RunCase{"job.enqueue(ids)", ""},
                    // An instance has no bare `perform_later`.
                    RunCase{"perform_later(id)", ""},
                    // A class that nothing here defines is not one of ours.
                    RunCase{"Gem::Job.perform_later(id)", ""},
                    // It hands the name on, and calls nothing.
                    RunCase{"job.send(:perform_later, id)", ""},
                    RunCase{"expect(SyncJob).to receive(:perform_later)", ""}));

// Each job of a list is run by the call around it. `Batch` has a `perform_all_later` of its own.
TEST(FrameworkRuns, EachListIsOfItsCall) {
    const Files batch{
        {"lib/batch.rb", "class Batch\n  def self.perform_all_later(jobs)\n  end\nend\n"}};
    const std::string own = "Batch.perform_all_later([MailJob.new(1), MailJob.new(2)])";
    const std::string rails = "ActiveJob.perform_all_later([SyncJob.new(3), SyncJob.new(4)])";
    const std::string called = "lib/batch.rb:Batch::perform_all_later";
    // The last is of `ActiveJob`, which is not here and may be what `Batch` is.
    const std::string found = kSync + " " + called + " " + kMail + "? " + called + "?";
    EXPECT_EQ(edges_from(shop(own + "\n    " + rails, batch), "Cart::go"), found);
    EXPECT_EQ(edges_from(shop(rails + "\n    " + own, batch), "Cart::go"), found);
}

// Work that grew with the square of the list would blow the per-test budget.
TEST(FrameworkRuns, AListOfJobsCostsItsLength) {
    std::string jobs;
    for (int i = 0; i < 20'000; ++i) {
        jobs += "SyncJob.new(" + std::to_string(i) + "),\n";
    }
    EXPECT_EQ(
        edges_from(shop("ActiveJob.perform_all_later([\n" + jobs + "MailJob.new(1)])"), "Cart::go"),
        kMail + " " + kSync);
}

TEST(FrameworkRuns, AnInheritedPerformIsTheBases) {
    const Files base{{"app/jobs/base_job.rb", "class BaseJob < ApplicationJob\n  def perform\n"
                                              "  end\nend\n"},
                     {"app/jobs/late_job.rb", "class LateJob < BaseJob\nend\n"}};
    EXPECT_EQ(edges_from(shop("LateJob.perform_later", base), "Cart::go"),
              "app/jobs/base_job.rb:BaseJob::perform");
}

TEST(FrameworkRuns, AModuleGivesItToAWorker) {
    const Files worker{
        {"app/workers/pull_worker.rb",
         "class PullWorker\n  include Sidekiq::Worker\n  include Pulls\nend\n"},
        {"app/workers/concerns/pulls.rb", "module Pulls\n  def perform\n  end\nend\n"}};
    EXPECT_EQ(edges_from(shop("PullWorker.perform_async", worker), "Cart::go"),
              "app/workers/concerns/pulls.rb:Pulls::perform");
}

// The class around says who runs, in a method of the class, in one of an instance and in a body.
TEST(FrameworkRuns, AClassThatRunsItself) {
    const auto job = [](const std::string& methods) {
        return Files{{"again.rb", "class Again\n  include Sidekiq::Job\n" + methods +
                                      "  def perform(id)\n  end\nend\n"},
                     {"other.rb", "class Other\n  def perform(id)\n  end\nend\n"}};
    };
    const std::string own = "again.rb:Again::perform";
    EXPECT_EQ(edges_from(job("  def go\n    self.class.perform_in(5, 1)\n  end\n"), "Again::go"),
              own);
    EXPECT_EQ(edges_from(job("  def go\n    self.class.set(queue: :x).perform_async(1)\n  end\n"),
                         "Again::go"),
              own);
    EXPECT_EQ(edges_from(job("  def self.go\n    perform_async(1)\n  end\n"), "Again::go"), own);
    EXPECT_EQ(
        edges_from(job("  def self.go\n    set(queue: :x).perform_async(1)\n  end\n"), "Again::go"),
        own);
    EXPECT_EQ(edges_from(job("  def self.go\n    self.perform_async(1)\n  end\n"), "Again::go"),
              own);
    // An instance has none of these.
    EXPECT_EQ(edges_from(job("  def go\n    perform_async(1)\n  end\n"), "Again::go"), "");
}

// What the class says it does is what happens: its own `perform_later` calls whatever it calls.
TEST(FrameworkRuns, AClassWithItsOwnMethodOfThatNameRunsThat) {
    const Files own{{"own.rb", "class Own\n  def self.perform_later(id)\n    log(id)\n  end\n\n"
                               "  def perform(id)\n  end\nend\n"},
                    {"use.rb", "class Use\n  def go\n    Own.perform_later(1)\n  end\nend\n"}};
    EXPECT_EQ(edges_from(own, "Use::go"), "own.rb:Own::perform_later");
}

// A wrapper in the base most likely ends in `perform`: a guess, for its body is what says so.
TEST(FrameworkRuns, ABasesMethodOfThatNameLeavesAGuess) {
    const Files based{
        {"base.rb", "class Base\n  def self.perform_later(id)\n    log(id)\n  end\nend\n"},
        {"job.rb", "class Job < Base\n  def perform(id)\n  end\nend\n"},
        {"use.rb", "class Use\n  def go\n    Job.perform_later(1)\n  end\nend\n"}};
    EXPECT_EQ(edges_from(based, "Use::go"), "base.rb:Base::perform_later job.rb:Job::perform?");
}

TEST(FrameworkRuns, TheEdgeFollowsWhatTheJobHas) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    const std::string empty = "class Job\nend\n";
    test::load(g, {{"job.rb", empty},
                   {"use.rb", "class Use\n  def go\n    Job.perform_now(1)\n"
                              "  end\nend\n"}});
    const std::string edge = "-> job.rb:Job::perform\n";
    EXPECT_EQ(test::reference_edges(g).find(edge), std::string::npos);
    test::feed(g, "job.rb", "class Job\n  def perform\n  end\nend\n");
    g.settle();
    EXPECT_NE(test::reference_edges(g).find(edge), std::string::npos) << test::reference_edges(g);
    test::feed(g, "job.rb", empty);
    g.settle();
    EXPECT_EQ(test::reference_edges(g).find(edge), std::string::npos);
}

Files laravel(const std::string& body) {
    const std::string job = "<?php\nnamespace App\\Jobs;\n\nclass SendInvoice\n{\n"
                            "    use Dispatchable;\n\n    public function handle(): void {}\n}\n";
    const std::string event = "<?php\nnamespace App\\Events;\n\nclass Paid\n{\n"
                              "    use Dispatchable;\n}\n";
    const std::string listener = "<?php\nnamespace App\\Listeners;\n\nclass OnPaid\n{\n"
                                 "    public function handle($event): void {}\n}\n";
    return {{"composer.json", R"({"autoload":{"psr-4":{"App\\":"app/"}}})"},
            {"app/Jobs/SendInvoice.php", job},
            {"app/Events/Paid.php", event},
            {"app/Listeners/OnPaid.php", listener},
            {"app/Http/Controllers/OrderController.php",
             "<?php\nnamespace App\\Http\\Controllers;\n\nuse App\\Events\\Paid;\n"
             "use App\\Jobs\\SendInvoice;\n\nclass OrderController\n{\n"
             "    public function store($order, $job)\n    {\n        " +
                 body + "\n    }\n}\n"}};
}

TEST(FrameworkRuns, LaravelHandlesWhatIsDispatched) {
    const std::string handle = "app/Jobs/SendInvoice.php:App\\Jobs\\SendInvoice::handle";
    const std::map<std::string, std::string> said{
        {"SendInvoice::dispatch($order);", handle},
        {"SendInvoice::dispatchSync($order);", handle},
        {"SendInvoice::dispatchIf($order, 1);", handle},
        {"SendInvoice::dispatch($order)->onQueue('x');", handle},
        {"dispatch(new SendInvoice($order));", handle},
        {"$this->dispatch(new SendInvoice($order));", handle},
        {"Bus::dispatchSync(new SendInvoice($order));", handle},
        // An event has no `handle`, and which listener hears it is not read: nothing is guessed.
        {"Paid::dispatch($order);", ""},
        {"dispatch($job);", ""},
        {"$job->dispatch($order);", ""}};
    for (const auto& [body, expected] : said) {
        EXPECT_EQ(edges_from(laravel(body), "App\\Http\\Controllers\\OrderController::store"),
                  expected)
            << body;
    }
}

TEST(FrameworkRuns, CeleryRunsATaskThatIsAClass) {
    const Files tasks{
        {"tasks.py", "from celery import Task, shared_task\n\n\nclass Resize(Task):\n"
                     "    def run(self, x):\n        return x\n\n\n"
                     "class Other:\n    def run(self):\n        return 1\n\n\n"
                     "@shared_task\ndef add(x):\n    return x\n"},
        {"use.py", "from tasks import Resize, add\n\n\ndef made():\n    Resize().delay(1)\n\n\n"
                   "def held():\n    task = Resize()\n    task.apply_async((1,))\n\n\n"
                   "def unknown(task):\n    task.delay(1)\n\n\ndef named():\n    add.delay(1)\n"}};
    EXPECT_EQ(edges_from(tasks, "made"), "tasks.py:Resize tasks.py:Resize.run");
    EXPECT_EQ(edges_from(tasks, "held"), "tasks.py:Resize tasks.py:Resize.run");
    EXPECT_EQ(edges_from(tasks, "unknown"), "");
    EXPECT_EQ(edges_from(tasks, "named", "reads"), "tasks.py:add");
}

} // namespace
