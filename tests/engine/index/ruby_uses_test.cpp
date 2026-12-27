// What Ruby and what is around it call by a name that no code spells whole: a list of words, a
// setter, an attribute of a page, a YAML file.
#include "engine/index/architecture.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/use_lines.hpp"
#include "engine/render/uses.hpp"
#include "name_uses_fixture.hpp"

#include <set>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

using RubyUses = NameUses;
using Places = std::set<std::string>;

class SpelledUses : public RubyUses {
protected:
    Places quoted(const std::string& spec) const {
        Places out;
        for (const auto& use : scan(spec).quoted) {
            out.insert(at(use.file, use.line));
        }
        return out;
    }
};

TEST_F(SpelledUses, AListOfWordsNamesEach) {
    load({{"till.rb", "class Till\n  def open\n  end\n\n  def shut\n  end\n\n  def count\n  end\n"
                      "end\n"},
          {"use.rb", "%i[open other].each { |m| till.send(m) }\n"
                     "%w[shut other].each { |m| till.public_send(m) }\n"
                     "%w[recount un-count].each { |m| till.send(m) }\n"
                     "puts %q[count this]\n"}});
    EXPECT_EQ(unexplained("Till.open"), (Places{"use.rb:1"})) << "as `:open` is";
    EXPECT_EQ(quoted("Till.shut"), (Places{"use.rb:2"})) << "as `\"shut\"` is";
    EXPECT_EQ(unexplained("Till.count"), Places{});
    EXPECT_EQ(quoted("Till.count"), Places{});
}

TEST_F(SpelledUses, ASetterIsCalledByItsAttribute) {
    load({{"note.rb",
           "class Note\n  attr_writer :title\n\n  def body=(v)\n    @body = v\n  end\nend\n"},
          {"use.rb", "class Use\n  def go(note)\n    note.update(title: 1, body: 2)\n"
                     "    params.permit(:title, :other)\n    log %i[body]\n    title = body(note)\n"
                     "    note.title == 1\n    title\n    note.title <= 1\n"
                     "    note.title >= 1\n    note.title <=> 1\n"
                     "  end\nend\n"},
          {"set.rb", "class Set\n  def go(note)\n    note.body = 1\n    note.title <<= 1\n"
                     "  end\nend\n"}});
    EXPECT_EQ(told("Note::title="), (Places{"set.rb:4", "use.rb:3"}));
    EXPECT_EQ(quoted("Note::title="), (Places{"use.rb:4"}));
    EXPECT_EQ(told("Note::body="), (Places{"set.rb:3", "use.rb:3"}));
    EXPECT_EQ(quoted("Note::body="), (Places{"use.rb:5"}));
}

TEST_F(SpelledUses, RegisteredCallsAreUsesOnlyOfTheirReceiver) {
    load({{"one.rb", "class One\n  def perform = 1\nend\n"},
          {"two.rb", "class Two\n  def perform = 2\nend\n"},
          {"use.rb", "require_relative 'one'\nrequire_relative 'two'\n"
                     "def go(job)\n  One.perform_later\n  Two.perform_async\n"
                     "  One.new.perform\n  job.perform_now\n  # One.perform_in(2)\n"
                     "  perform_async = nil\nend\n"}});
    EXPECT_EQ(listed("One#perform"), (Places{"use.rb:4", "use.rb:6"}));
    EXPECT_EQ(listed("Two#perform"), (Places{"use.rb:5"}));
    EXPECT_EQ(unexplained("One#perform"), (Places{"use.rb:7"}));
    const auto sites = indexer::reference_sites(*snap_, node("One#perform"));
    ASSERT_EQ(sites.size(), 2U);
    EXPECT_EQ(sites.front().as, "perform_later");
    EXPECT_EQ(sites.front().end - sites.front().begin, 13U);
    const auto text = slurp(repo() / "use.rb");
    auto changed = text;
    changed.replace(changed.find("One.perform_later"), 3, "two");
    spit(repo() / "use.rb", changed);
    EXPECT_EQ(unexplained("One#perform"), (Places{"use.rb:4", "use.rb:6", "use.rb:7"}));
}

TEST_F(SpelledUses, BoundedCallLinesDecodeOnlyRequestedCallerFiles) {
    Files files{{"job.rb", "class Job\n  def perform = 1\nend\n"}};
    for (unsigned i = 0; i < 40; ++i) {
        files.emplace_back("caller" + std::to_string(i) + ".rb",
                           "require_relative 'job'\ndef first\n  Job.perform_later\nend\n"
                           "def second\n  Job.new.perform\nend\n# caller " +
                               std::to_string(i) + "\n");
    }
    load(files);
    snap_.reset();
    index_.reset();
    index_ = open();
    index_->load_answers();
    snap_ = index_->snapshot();
    const auto job = node("Job#perform");
    const auto caller = node("caller0.rb:first");
    const auto second = node("caller0.rb:second");
    const auto caller_file = snap_->graph().ref(caller).file;
    const std::vector<indexer::UseEdge> edges{{caller, job}, {second, job}};
    EXPECT_EQ(indexer::use_lines(*snap_, edges, {.root = repo()}),
              (std::vector<std::vector<std::uint32_t>>{{3}, {6}}));
    for (std::uint32_t file = 0; file < snap_->files().size(); ++file) {
        if (snap_->files()[file]->path.starts_with("caller") && file != caller_file) {
            EXPECT_FALSE(snap_->files()[file]->extracted->decoded()) << snap_->files()[file]->path;
        }
    }
}

const Files kPage{{"app/javascript/controllers/chat_controller.js",
                   "import { Controller } from '@hotwired/stimulus'\n\nexport default class "
                   "extends Controller {\n"
                   "  send() { return 1 }\n\n  close() { return 2 }\n}\n"},
                  {"app/javascript/controllers/admin/box_controller.js",
                   "import { Controller } from '@hotwired/stimulus'\n\nexport default class "
                   "extends Controller {\n"
                   "  close() { return 2 }\n}\n"},
                  {"app/views/a.html.erb",
                   "<a data-action=\"click->chat#send\">x</a>\n"
                   "<%= tag.div data: { action: \"focus->chat#open blur->chat#close:once\" } %>\n"
                   "<%= tag.div data: { action: \"click->admin--box#close\" } %>\n"},
                  {"app/helpers/a_helper.rb",
                   "module AHelper\n  def box\n"
                   "    tag.div(data: { action: \"change->chat#send\" })\n"
                   "    log(\"send\")\n    socket.send(1)\n  end\nend\n"}};

TEST_F(SpelledUses, APageBindsAnEventToAController) {
    load(kPage);
    const std::string chat = "app/javascript/controllers/chat_controller.js:";
    EXPECT_EQ(unexplained(chat + "send"),
              (Places{"app/helpers/a_helper.rb:3", "app/views/a.html.erb:1"}));
    EXPECT_EQ(quoted(chat + "send"), Places{});
    EXPECT_EQ(unexplained(chat + "close"), (Places{"app/views/a.html.erb:2"}))
        << "the third line's is the other controller's";
}

TEST_F(SpelledUses, AYamlFileNamesAClass) {
    load({{"app/sweep_job.rb", "class SweepJob\n  def perform\n  end\nend\n\nmodule Shop\n"
                               "  class Sweep\n  end\nend\n\nclass Perform\nend\n"},
          {"config/cron.yml", "# SweepJob runs at night\nsweep:\n  class: SweepJob\n"
                              "  job_class: \"Shop::Sweep\"\n  description: Runs the SweepJob\n"
                              "  title: SweepJob\n  args: [perform]\n"}});
    EXPECT_EQ(unexplained("SweepJob"), (Places{"config/cron.yml:3"}));
    EXPECT_EQ(quoted("SweepJob"), (Places{"config/cron.yml:6"}));
    EXPECT_EQ(unexplained("Shop::Sweep"), (Places{"config/cron.yml:4"}));
    EXPECT_EQ(unexplained("Shop"), (Places{"config/cron.yml:4"}));
    EXPECT_EQ(unexplained("SweepJob.perform"), Places{}) << "no class";
}

// "None" is said of the files that were read, and of no others.
TEST_F(SpelledUses, ANoneSaysWhereItLooked) {
    load({{"a.rb", "class Till\n  def alone\n  end\nend\n"}});
    EXPECT_EQ(render::unexplained(*snap_, scan("Till.alone"), 3),
              "none found in the indexed files");
    load({{"a.rb", "class Till\n  def alone\n  end\nend\n"},
          {"a.html.erb", "<p></p>\n"},
          {"a.json", "{\"alone\": 1}\n"}});
    EXPECT_EQ(render::unexplained(*snap_, scan("Till.alone"), 3),
              "none found in the indexed files of erb and ruby");
}

// `let(:total)` is a method of its example group: what else is called so is none of its uses,
// but for shared examples, which run with what includes them.
TEST_F(SpelledUses, AMethodOfAnExampleGroupIsUsedInIt) {
    load({{"spec/a_spec.rb", "describe \"x\" do\n  let(:total) { 1 }\n  it { total }\n"
                             "  it { check(:total) }\nend\n\n"
                             "describe \"y\" do\n  it { row[:total] }\nend\n"},
          {"spec/support/shared.rb",
           "shared_examples \"a sum\" do\n  it { total }\nend\n\nputs total\n"},
          {"app/bill.rb", "class Bill\n  def go(x)\n    x.total\n  end\nend\n"}});
    EXPECT_EQ(listed("total"), (Places{"spec/a_spec.rb:3"}));
    EXPECT_EQ(unexplained("total"), (Places{"spec/a_spec.rb:4", "spec/support/shared.rb:2"}));
}

// A guess that a program calls what its tests define is the last to read.
TEST_F(SpelledUses, WhatATestDefinesIsGuessedLast) {
    load({{"spec/fake.rb", "class Fake\n  def total\n  end\nend\n"},
          {"a/bill.rb", "class Bill\n  def total\n  end\nend\n"},
          {"zoo/bill.rb", "class Zoo\n  def total\n  end\nend\n"},
          {"app/use.rb", "class Use\n  def go(x)\n    x.total\n  end\nend\n"}});
    const auto rows = indexer::resolve_symbol(*snap_, "Use::go");
    ASSERT_EQ(rows.size(), 1U);
    std::vector<std::string> paths;
    for (const auto& each :
         indexer::relations(*snap_, snap_->row_node(rows.front()), true).outgoing) {
        paths.push_back(indexer::view(*snap_, each.node).path);
    }
    EXPECT_EQ(paths, (std::vector<std::string>{"a/bill.rb", "zoo/bill.rb", "spec/fake.rb"}));
}

} // namespace
} // namespace ulsp::test
