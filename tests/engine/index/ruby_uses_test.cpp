// What Ruby and what is around it call by a name that no code spells whole: a list of words, a
// setter, an attribute of a page, a YAML file.
#include "engine/index/architecture.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/render/uses.hpp"
#include "name_uses_fixture.hpp"

#include <map>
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

/// Ruby takes any sign for the ends of such a list, and Elixir eight pairs. (`=` the grammar does
/// not read as one, and `_` is a part of the word that is looked for.)
TEST_F(SpelledUses, AListOfWordsMayStandBetweenAnySigns) {
    const std::string method = "class Till\n  def open\n  end\nend\n";
    std::string text;
    int line = 0;
    std::map<std::string, Places> wanted;
    for (const std::string kind : {"i", "I", "w", "W"}) {
        for (const std::string signs :
             {"()", "[]", "{}", "<>", "||", "''", "\"\"", "``", "!!", "//", "--", "++", "**",
              "^^", "~~", "@@", "##", "$$", "%%", "&&",   ",,", "..", "::", ";;", "??", "\\\\"}) {
            text += "z = %" + kind + signs[0] + "open shut" + signs[1] + "\n";
            text += "z = %" + kind + signs[0] + "shut open" + signs[1] + "\n";
            for (int i = 0; i < 2; ++i) {
                wanted[kind].insert("use.rb:" + std::to_string(++line));
            }
        }
    }
    load({{"till.rb", method}, {"use.rb", text}});
    wanted["i"].merge(wanted["I"]);
    wanted["w"].merge(wanted["W"]);
    Places symbols;
    Places strings;
    const auto uses = scan("Till.open", text.size()); // more than an answer is asked for
    for (const auto& use : uses.unexplained) {
        symbols.insert(at(use.file, use.line));
    }
    for (const auto& use : uses.quoted) {
        strings.insert(at(use.file, use.line));
    }
    EXPECT_EQ(symbols, wanted["i"]);
    EXPECT_EQ(strings, wanted["w"]);
}

TEST_F(SpelledUses, APartOfAWordIsNoneOfTheList) {
    load({{"till.rb", "class Till\n  def open\n  end\nend\n"},
          {"use.rb", "z = %i'un-open open-it x.open'\nz = %I'open#{1} #{1}open a#{1}'\n"
                     "z = %I'#{1} open'\n"}});
    EXPECT_EQ(unexplained("Till.open"), (Places{"use.rb:3"}));
}

TEST_F(SpelledUses, ASigilMayStandBetweenAnyOfItsSigns) {
    std::string text = "defmodule Use do\n";
    Places wanted;
    int line = 1;
    for (const std::string signs : {"()", "[]", "{}", "<>", "||", "''", "\"\"", "//"}) {
        text += "  @a" + std::to_string(line) + " ~w" + signs[0] + "open shut" + signs[1] + "a\n";
        wanted.insert("use.ex:" + std::to_string(++line));
    }
    text += "  def one(x), do: ~w(open#{x} shut)a\n  def two(x), do: ~w(#{x}open shut)a\nend\n";
    load({{"till.ex", "defmodule Till do\n  def open(x), do: x\nend\n"}, {"use.ex", text}});
    EXPECT_EQ(unexplained("Till.open"), wanted);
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

// `perform_later` spells no `perform`: each is a use of the job it names alone, and one that may be
// of this job is told as such. A mock and a comment name the word and run nothing.
TEST_F(SpelledUses, AnEnqueueIsAUseOfItsJob) {
    load({{"one.rb", "class One\n  def perform\n  end\nend\n"},
          {"two.rb", "class Two\n  def perform\n  end\nend\n"},
          {"held.rb", "Chosen = pick(One, Two)\n"},
          {"use.rb", "require_relative 'one'\nrequire_relative 'two'\n"
                     "class Use\n  def go\n    One.perform_later; Two.perform_later\n"
                     "    Two.set(wait: 5).perform_async\n    # One.perform_in(2)\n"
                     "    expect(One).to receive(:perform_later)\n    One.perform_now\n"
                     "  end\nend\n"},
          {"any.rb", "class Any\n  def held(job)\n    job.perform_now\n  end\n\n"
                     "  def chosen\n    Chosen.perform_later\n  end\nend\n"}});
    EXPECT_EQ(listed("One#perform"), (Places{"any.rb:3", "use.rb:5", "use.rb:9"}));
    EXPECT_EQ(listed("Two#perform"), (Places{"any.rb:3", "use.rb:5", "use.rb:6"}));
    EXPECT_EQ(unexplained("One#perform"), (Places{"any.rb:7"}));
    EXPECT_EQ(unexplained("Two#perform"), (Places{"any.rb:7"}));
    for (const auto& site : indexer::settled_sites(*snap_, node("One#perform"), {.root = repo()})) {
        EXPECT_EQ(site.certain, at(site.file, site.line) != "any.rb:3");
    }
}

// The class of the call has a method of that name: its body says what it runs.
TEST_F(SpelledUses, AClassWithItsOwnEnqueueHidesNothing) {
    load({{"own.rb", "class Own\n  def self.perform_later(id)\n    new.perform(id)\n  end\n\n"
                     "  def perform(id)\n  end\nend\n"},
          {"use.rb", "class Use\n  def go\n    Own.perform_later(1)\n  end\nend\n"}});
    EXPECT_EQ(listed("Own#perform"), (Places{"own.rb:3"}));
    EXPECT_EQ(unexplained("Own#perform"), Places{});
    EXPECT_EQ(listed("Own.perform_later"), (Places{"use.rb:3"}));
}

// `delegate :total, to: :cart` is a method of the order and a use of the cart's.
TEST_F(SpelledUses, ADelegateIsAUse) {
    load(
        {{"app/models/base.rb", "class Base < ActiveRecord::Base\nend\n"},
         {"app/models/cart.rb", "class Cart < Base\n  def total\n  end\n\n  def tax\n  end\nend\n"},
         {"app/models/order.rb", "class Order < Base\n  belongs_to :cart\n"
                                 "  delegate :total, to: :cart\n"
                                 "  delegate :tax, to: :other\nend\n"},
         {"app/models/use.rb", "class Use\n  def go\n    Order.new.total\n  end\nend\n"}});
    EXPECT_EQ(listed("Cart#total"), (Places{"app/models/order.rb:3"}));
    EXPECT_EQ(unexplained("Cart#total"), Places{});
    EXPECT_EQ(listed("Order#total"), (Places{"app/models/use.rb:3"}));
    EXPECT_EQ(told("Cart#tax"), (Places{"app/models/order.rb:4"}));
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
