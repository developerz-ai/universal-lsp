// `ulsp map --mode unreferenced` and `relations`: uses include calls through framework APIs.
#include "cli_fixture.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliUnused : public CliFixture {
protected:
    void expect_incoming_calls(std::string_view method, std::string_view path,
                               const std::vector<std::uint32_t>& lines) {
        SCOPED_TRACE(method);
        const auto r = run({"relations", method, "--json"});
        ASSERT_EQ(r.exit, Exit::ok) << r.err;
        const auto doc = r.json();
        const auto data = doc.root().require("data");
        const auto callers = data.require("callers").elements();
        ASSERT_EQ(callers.size(), 1U) << r.out;
        EXPECT_EQ(data.require("total_incoming").as_uint32(), 1U);
        EXPECT_EQ(data.require("uncertain_incoming").as_uint32(), 0U);
        const auto caller = callers.front();
        EXPECT_EQ(caller.require("edge").as_string(), "calls");
        EXPECT_EQ(caller.require("name").as_string(), "Scheduler::schedule");
        EXPECT_EQ(caller.require("path").as_string(), path);
        EXPECT_EQ(caller.require("line").as_int(), 4);
        std::vector<std::uint32_t> actual;
        for (const auto& line : caller.require("use_lines").elements()) {
            actual.push_back(line.as_uint32());
        }
        EXPECT_EQ(actual, lines) << r.out;
    }

    void expect_only_the_spare_method_is_unused(std::string_view path) {
        const auto r = run({"map", "--mode", "unreferenced", path});
        ASSERT_EQ(r.exit, Exit::ok) << r.err;
        EXPECT_NE(r.out.find("spare"), std::string::npos) << r.out;
        EXPECT_EQ(r.out.find("perform"), std::string::npos) << r.out;
    }
};

// What says that it overrides something is called through that, which no file here declares.
TEST_F(CliUnused, WhatOverridesALibrarysMethodIsNotUnused) {
    spit(repo() / "over/A.java", "class A extends lib.Base {\n  @Override void zapJava() {}\n"
                                 "  void spareJava() {}\n}\n");
    spit(repo() / "over/b.kt", "class B : lib.Base() {\n  override fun zapKotlin() {}\n}\n");
    spit(repo() / "over/c.cs",
         "class C : Lib.Base {\n  protected override void ZapSharp() {}\n}\n");
    spit(repo() / "over/d.swift", "class D: LibBase {\n  override func zapSwift() {}\n}\n");
    spit(repo() / "over/e.scala", "class E extends Lib {\n  override def zapScala(): Int = 1\n}\n");
    spit(repo() / "over/f.ts", "class F extends LibBase {\n  override zapScript() {}\n}\n");
    spit(repo() / "over/g.py", "from typing import override\n\n\nclass G(LibBase):\n"
                               "    @override\n    def zap_python(self): ...\n");
    spit(repo() / "over/h.php", "<?php\nclass H extends LibBase {\n"
                                "  #[\\Override] protected function zapPhp() {}\n}\n");
    spit(repo() / "over/i.dart", "class I extends LibBase {\n  @override\n  // why\n  @protected\n"
                                 "  void zapDart() {}\n  void spareDart() {}\n"
                                 "  @override\n  int get zapGetter => 1;\n}\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto r = run({"map", "--mode", "unreferenced", "over"});
    EXPECT_NE(r.out.find("A.spareJava"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("I.spareDart"), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("or they override what is not indexed"), std::string::npos) << r.out;
    for (const char* overrides : {"zapJava", "zapKotlin", "ZapSharp", "zapSwift", "zapScala",
                                  "zapScript", "zap_python", "zapPhp", "zapDart", "zapGetter"}) {
        EXPECT_EQ(r.out.find(overrides), std::string::npos) << overrides << "\n" << r.out;
    }
}

TEST_F(CliUnused, ActiveJobCallsReachOnlyTheirOwnInstanceMethods) {
    fs::remove_all(repo());
    spit(repo() / "Gemfile", "gem 'rails'\n");
    spit(
        repo() / "config/application.rb",
        "require 'rails/all'\nmodule Shop\n  class Application < Rails::Application\n  end\nend\n");
    spit(repo() / "app/jobs/application_job.rb", "class ApplicationJob < ActiveJob::Base\nend\n");
    spit(repo() / "lib/sync_job.rb", "class SyncJob < ApplicationJob\n"
                                     "  def perform(id) = id\nend\n");
    spit(repo() / "lib/notify_job.rb", "class NotifyJob < ApplicationJob\n"
                                       "  def perform(id) = id\nend\n");
    // Outside app/jobs, only an incoming enqueue keeps perform out of the unused map.
    spit(repo() / "lib/job_helper.rb", "class JobHelper\n  def spare = nil\nend\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto before = run({"map", "--mode", "unreferenced", "lib"});
    ASSERT_EQ(before.exit, Exit::ok) << before.err;
    EXPECT_NE(before.out.find("SyncJob::perform"), std::string::npos) << before.out;
    EXPECT_NE(before.out.find("NotifyJob::perform"), std::string::npos) << before.out;
    // The same caller calls two jobs, using the same spelling for one call to each.
    spit(repo() / "app/services/scheduler.rb", "require_relative '../../lib/sync_job'\n"
                                               "require_relative '../../lib/notify_job'\n"
                                               "class Scheduler\n"
                                               "  def schedule(id)\n"
                                               "    SyncJob.perform_later(id)\n"
                                               "    NotifyJob.perform_later(id)\n"
                                               "    SyncJob.perform_now(id)\n"
                                               "  end\nend\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);

    expect_incoming_calls("SyncJob#perform", "app/services/scheduler.rb", {5, 7});
    expect_incoming_calls("NotifyJob#perform", "app/services/scheduler.rb", {6});
    expect_only_the_spare_method_is_unused(".");
}

TEST_F(CliUnused, SidekiqSchedulingCallsReachTheInstanceMethodAtEachLine) {
    fs::remove_all(repo());
    spit(repo() / "Gemfile", "gem 'sidekiq'\n");
    spit(repo() / "jobs/report_worker.rb", "require 'sidekiq'\nclass ReportWorker\n"
                                           "  include Sidekiq::Job\n"
                                           "  def perform(id) = id\n  def spare = nil\nend\n");
    spit(repo() / "scheduler.rb", "require_relative 'jobs/report_worker'\n\nclass Scheduler\n"
                                  "  def schedule(id)\n"
                                  "    ReportWorker.perform_async(id)\n"
                                  "    ReportWorker.perform_in(60, id)\n"
                                  "    ReportWorker.perform_at(Time.now + 60, id)\n"
                                  "  end\nend\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);

    expect_incoming_calls("ReportWorker#perform", "scheduler.rb", {5, 6, 7});
    expect_only_the_spare_method_is_unused("jobs");
}

} // namespace
} // namespace ulsp::test
