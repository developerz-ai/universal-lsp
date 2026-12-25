// What Ruby and what is around it call by a name that no code spells whole: a list of words, a
// setter, an attribute of a page, a YAML file.
#include "engine/index/architecture.hpp"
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
                     "    note.title == 1\n    title\n  end\nend\n"},
          {"set.rb", "class Set\n  def go(note)\n    note.body = 1\n  end\nend\n"}});
    EXPECT_EQ(unexplained("Note::title="), (Places{"use.rb:3"}));
    EXPECT_EQ(quoted("Note::title="), (Places{"use.rb:4"}));
    EXPECT_EQ(told("Note::body="), (Places{"set.rb:3", "use.rb:3"}));
    EXPECT_EQ(quoted("Note::body="), (Places{"use.rb:5"}));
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

} // namespace
} // namespace ulsp::test
