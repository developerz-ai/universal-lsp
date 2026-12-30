// What `create(:till)` of FactoryBot and `Fabricate(:till)` name and give: the factory `till`, and
// a Till (plugins/ruby/queries/facts.scm, extract/ruby_factories.hpp, resolve/providers.cpp).
#include "edges_from.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// Two classes with a `close`, and what `factories` says.
Files shop(const std::string& factories, const Files& more = {}) {
    Files out{{"app/models/till.rb", "class Till\n  def close\n  end\nend\n"},
              {"app/models/shop/door.rb", "module Shop\n  class Door\n    def close\n    end\n"
                                          "  end\nend\n"},
              {"spec/factories.rb", "FactoryBot.define do\n" + factories + "end\n"}};
    for (const auto& [path, text] : more) {
        out[path] = text;
    }
    return out;
}

const std::string kTill = "  factory :till do\n    side { 1 }\n  end\n";
const std::string kDoor = "  factory :door, class: \"Shop::Door\"\n";
const std::string kClose = "app/models/till.rb:Till::close";
const std::string kDoorClose = "app/models/shop/door.rb:Shop::Door::close";
const std::string kEither = kDoorClose + "? " + kClose + "?";
const std::string kFactory = "spec/factories.rb:till";

/// What `go`, a test with `body`, uses beside the shop.
std::string of_test(const std::string& body, const std::string& factories = kTill) {
    return test::edges_from(shop(factories, {{"spec/a_test.rb", "class ATest < Case\n"
                                                                "  def test_go\n    " +
                                                                    body + "\n  end\nend\n"}}),
                            "ATest::test_go");
}

struct Made {
    std::string name;
    std::string line;
    std::string cls;   // the class `line` has an edge to
    std::string close; // what `create(<name>).close` calls
};

TEST(RubyFactories, OneMakesTheClassOfItsNameOrOfItsOptions) {
    const std::string till = "app/models/till.rb:Till";
    const std::string door = "app/models/shop/door.rb:Shop::Door";
    const std::vector<Made> all{
        {"till", "factory :till", till, kClose},
        {"till", "factory :till do\n    side { 1 }\n  end", till, kClose},
        {"till", "factory :till, traits: [:open]", till, kClose},
        {"till", "factory :till, class: 'Shop::Door'", door, kDoorClose},
        {"big_till", "factory :big_till, class: \"Till\"", till, kClose},
        {"big_till", "factory :big_till, :class => '::Till'", till, kClose},
        {"big_till", "factory :big_till, class: Shop::Door", "",
         kDoorClose}, // the constant is a use
        {"till", "Fabricator(:till)", till, kClose},
        {"big_till", "Fabricator(:big_till, from: 'Shop::Door')", door, kDoorClose},
        // A `Door` of the top level, which is not here, is no `Shop::Door`.
        {"door", "factory :door", "", kEither},
        {"door", "factory :door, class: 'Door'", "", kEither},
        // Worked out, or not read.
        {"till", "factory :till, class: Shop.kind", "", kEither},
        {"till", "factory :till, class: :door", "", kEither},
        {"till", "factory :till, **options", "", kEither},
        // Of two that say the class the last counts, and what `**options` says nobody knows.
        {"till", "factory :till, class: 'Shop::Door', **options", "", kEither},
        {"till", "factory :till, class: 'Shop::Door', **options do\n    side { 1 }\n  end", "",
         kEither},
        {"till", "factory :till, **options, class: 'Shop::Door'", door, kDoorClose},
        {"till", "factory :till, class: 'Till', **options, class: 'Shop::Door'", door, kDoorClose},
        {"till", "factory :till, class: 'Shop::Door', &block", door, kDoorClose},
        {"big_till", "Fabricator(:big_till, from: 'Shop::Door', **options)", "", kEither},
        {"big_till", "Fabricator(:big_till, class_name: 'Shop::Door', from: 'Till')", door,
         kDoorClose},
        // Of a key given twice Ruby keeps the last, and one alone is what is called so.
        {"till", "factory :till, class: 'Till', class: 'Shop::Door'", door, kDoorClose},
        {"big_till", "Fabricator(:big_till, from: 'Till', from: 'Shop::Door')", door, kDoorClose},
        {"till", "Fabricator(:till, class_name:)", "", kEither}};
    for (const auto& [name, line, cls, close] : all) {
        const std::string factories = "  " + line + "\n";
        EXPECT_EQ(test::edges_from(shop(factories), name, "type_of"), cls) << line;
        const auto factory = " spec/factories.rb:" + name;
        EXPECT_EQ(of_test("create(:" + name + ").close", factories),
                  close == kEither ? factory.substr(1) + " " + kEither : close + factory)
            << line;
    }
}

TEST(RubyFactories, OneBuiltOnAnotherMakesWhatThatMakes) {
    const std::string nested = "  factory :till do\n    factory :open_till, traits: [:open] do\n"
                               "      factory :late_till\n    end\n"
                               "    factory :door, class: 'Shop::Door'\n  end\n";
    const auto uses = [&](const std::string& name) { return test::edges_from(shop(nested), name); };
    EXPECT_EQ(uses("open_till"), kFactory);
    EXPECT_EQ(uses("late_till"), "spec/factories.rb:open_till");
    EXPECT_EQ(uses("door"), kFactory) << "what the one around it sets, it has too";
    EXPECT_EQ(uses("till"), "");
    EXPECT_EQ(of_test("create(:late_till).close", nested), kClose + " spec/factories.rb:late_till");
    EXPECT_EQ(of_test("create(:door).close", nested), kDoorClose + " spec/factories.rb:door");
    for (const std::string line :
         {"factory :kid, parent: :till", "factory :kid, :parent => :till do\n  end",
          "Fabricator(:kid, from: :till)", "Fabricator(:kid, from: 'Shop::Door', from: :till)"}) {
        const auto files = shop(kTill, {{"spec/kids.rb", line + "\n"}});
        EXPECT_EQ(test::edges_from(files, "kid"), kFactory) << line;
        EXPECT_EQ(test::edges_from(files, "kid", "type_of"), "") << line;
        auto with = files;
        with["spec/a_test.rb"] = "class ATest < Case\n  def test_go\n    create(:kid).close\n"
                                 "  end\nend\n";
        EXPECT_EQ(test::edges_from(with, "ATest::test_go"), kClose + " spec/kids.rb:kid") << line;
    }
    // `**options` may name another, and other aliases.
    const std::string open = "  factory :kid, parent: :till, aliases: [:box], **options\n";
    EXPECT_EQ(test::edges_from(shop(kTill + open), "kid"), "");
    EXPECT_EQ(of_test("create(:box).close", kTill + open), kEither);
    const std::string sure = "  factory :kid, **options, parent: :till, aliases: [:box]\n";
    EXPECT_EQ(test::edges_from(shop(kTill + sure), "kid"), kFactory);
    EXPECT_EQ(of_test("create(:box)", kTill + sure), "spec/factories.rb:kid");
    // Of a key given twice Ruby keeps the last.
    const std::string twice = "  factory :kid, parent: :door, parent: :till, aliases: [:box], "
                              "aliases: [:drawer]\n";
    EXPECT_EQ(test::edges_from(shop(kTill + kDoor + twice), "kid"), kFactory);
    EXPECT_EQ(of_test("create(:box).close", kTill + twice), kEither);
    EXPECT_EQ(of_test("create(:drawer)", kTill + twice), "spec/factories.rb:kid");
    const std::string round = "  factory :a, parent: :b\n  factory :b, parent: :a\n";
    EXPECT_EQ(of_test("create(:a).close", round), "spec/factories.rb:a " + kEither);
}

TEST(RubyFactories, WhatMakesOneIsGivenAnInstance) {
    for (const std::string made :
         {"create(:till)", "build(:till, :open)", "build_stubbed(:till, side: 2)", "create :till",
          "FactoryBot.create(:till)", "FactoryGirl.build(:till)", "Fabricate(:till)",
          "Fabricate.build(:till)", "::FactoryBot.create(:till)",
          // The libraries look a factory up by the symbol of what they are given.
          "FactoryBot.create('till')", "FactoryBot.build(\"till\", :open)", "Fabricate('till')"}) {
        EXPECT_EQ(of_test("x = " + made + "\n    x.close"), kClose + " " + kFactory) << made;
    }
    EXPECT_EQ(of_test("create(:till).close"), kClose + " " + kFactory);
    EXPECT_EQ(of_test("@x = create(:till)\n    @x.close"), kClose + " " + kFactory);
    for (const std::string called : {"[:box, :drawer]", "%i[drawer box]", ":drawer"}) {
        EXPECT_EQ(of_test("create(:drawer).close", "  factory :till, aliases: " + called + "\n"),
                  kClose + " " + kFactory)
            << called;
    }
}

// A list, a hash: it names the factory, and what is called on it is no Till's.
TEST(RubyFactories, WhatMakesSeveralNamesItAlone) {
    for (const std::string made :
         {"create_list(:till, 3)", "build_pair(:till)", "attributes_for(:till)",
          "FactoryBot.create_list(:till, 3)", "::FactoryBot.create_list('till', 3)"}) {
        EXPECT_EQ(of_test("x = " + made + "\n    x.close"), kFactory + " " + kEither) << made;
    }
}

TEST(RubyFactories, OneThatIsMadeForAnotherIsNamedByIt) {
    for (const std::string line :
         {"till", "association :till", "association(:till, strategy: :build)",
          "association :drawer, factory: :till", "association :drawer, factory: [:till, :open]",
          "association :drawer, factory: %i[till open]", "trait(:full) { till }",
          "association :drawer, **options, factory: :till", "association :till, *traits",
          "trait :full do\n      till\n    end", "tills { [build(:till)] }",
          "after(:create) { |door| create_list(:till, 2, door: door) }"}) {
        EXPECT_EQ(test::edges_from(shop(kTill + "  factory :door, class: 'Shop::Door' do\n    " +
                                        line + "\n  end\n"),
                                   "door"),
                  kFactory)
            << line;
    }
    const std::string trait = "  factory :door, class: 'Shop::Door' do\n    trait(:open) { side "
                              "{ 1 } }\n    open\n    association :till, factory: :box\n"
                              "    association :till, factory: kind\n"
                              "    association :till, factory: [kind, :till]\n"
                              "    association :drawer, factory: :till, factory: kind\n"
                              // What `**options` gives instead, nobody knows.
                              "    association :drawer, factory: :till, **options\n"
                              "    association :drawer, factory: [:till, :open], **options\n"
                              "    association :till, **options\n  end\n";
    EXPECT_EQ(test::edges_from(shop(kTill + trait), "door"), "");
}

TEST(RubyFactories, ALetIsWhatItsBlockMakes) {
    const auto spec = [](const std::string& let) {
        return test::edges_from(
            shop(kTill + kDoor, {{"spec/a_spec.rb", "describe \"x\" do\n  " + let +
                                                        "\n  it(\"goes\") { t.close }\nend\n"}}),
            "goes");
    };
    const std::string let = " spec/a_spec.rb:t";
    EXPECT_EQ(spec("let(:t) { create(:till) }"), kClose + let);
    EXPECT_EQ(spec("let!(:t) { FactoryBot.build(:door) }"), kDoorClose + let);
    EXPECT_EQ(spec("let!(:t) { FactoryBot.build('door') }"), kDoorClose + let);
    EXPECT_EQ(spec("let(:t) do\n    create(:door, side: 1)\n  end"), kDoorClose + let);
    EXPECT_EQ(spec("let(:t) { create_list(:till, 2) }"), let.substr(1) + " " + kEither);
}

// Nothing is certain where the name is not one factory's, and none is made of another method.
TEST(RubyFactories, WithoutOneItIsAsBefore) {
    EXPECT_EQ(of_test("create(:till).close", ""), kEither);
    const auto two = of_test("create(:till).close", kTill + kTill);
    EXPECT_NE(two.find(kFactory + "?"), std::string::npos) << two;
    EXPECT_NE(two.find(kEither), std::string::npos) << two;
    EXPECT_EQ(of_test("shop.create(:till).close"), kEither) << "a method of the shop's";
    EXPECT_EQ(of_test("create('till').close"), kEither) << "most likely a method of its own";
    EXPECT_EQ(of_test("FactoryBot.create('a till').close"), kEither);
    EXPECT_EQ(of_test("FactoryBot.create(\"#{kind}\").close"), kEither);
    EXPECT_EQ(of_test("till"), "") << "a method or a variable is no factory";
    EXPECT_EQ(of_test("write(<<~RUBY)\n      create(:till)\n    RUBY"), "") << "another program";
    // Code of the program has no factories: what is called so there is most likely its own.
    const auto job = test::edges_from(
        shop(kTill, {{"app/jobs/job.rb", "class Job\n  def run\n    build(:till).close\n  end\n"
                                         "end\n"}}),
        "Job::run");
    for (const auto& guess : {kDoorClose, kClose, kFactory}) {
        EXPECT_NE(job.find(guess + "?"), std::string::npos) << job;
    }
}

/// After each edit the graph has to say what one made anew says.
class RubyFactoryEdits : public testing::Test {
protected:
    void start(Files files) {
        files_ = std::move(files);
        files_["spec/a_spec.rb"] = "describe \"x\" do\n  let(:t) { create(:till) }\n"
                                   "  it(\"goes\") { t.close }\nend\n";
        test::load(graph_, files_);
    }

    /// `to`: the edge of the example, but for the kind of a certain one.
    void step(const std::string& path, const std::string& text, const std::string& to) {
        SCOPED_TRACE(path + ":\n" + text);
        files_.insert_or_assign(path, text);
        test::feed(graph_, path, text);
        graph_.settle();
        graph::CodeGraph anew{parse::LanguageRegistry::builtin()};
        test::load(anew, files_);
        const auto now = test::reference_edges(graph_);
        EXPECT_EQ(now, test::reference_edges(anew));
        EXPECT_NE(now.find("spec/a_spec.rb:goes -calls" + to + "\n"), std::string::npos) << now;
    }

    void factories(const std::string& text, const std::string& to) {
        step("spec/factories.rb", "FactoryBot.define do\n" + text + "end\n", to);
    }

    Files files_;
    graph::CodeGraph graph_{parse::LanguageRegistry::builtin()};
};

TEST_F(RubyFactoryEdits, AnAnswerFollowsTheFactory) {
    start(shop(kTill));
    const std::string guess = "_candidate[heuristic of 2]-> " + kDoorClose;
    factories("  factory :till, class: 'Shop::Door'\n", "[resolved]-> " + kDoorClose);
    factories("  factory :tills\n", guess);
    factories("  factory :big, class: 'Till', aliases: [:till]\n", "[resolved]-> " + kClose);
    factories("  factory :big, class: 'Till'\n", guess);
    factories("  factory :door, class: 'Shop::Door' do\n    factory :till\n  end\n",
              "[resolved]-> " + kDoorClose);
    factories("  factory :till, parent: :box\n", guess);
    step("spec/more.rb", "Fabricator(:box, from: 'Shop::Door')\n", "[resolved]-> " + kDoorClose);
    step("spec/more.rb", "Fabricator(:box, from: 'Till')\n", "[resolved]-> " + kClose);
    factories(kTill, "[resolved]-> " + kClose);
    step("spec/more.rb", kTill, guess);
    step("spec/more.rb", "", "[resolved]-> " + kClose);
    step("app/models/till.rb", "class Desk\n  def close\n  end\nend\n",
         "_candidate[heuristic of 2]-> app/models/till.rb:Desk::close");
    step("app/models/till.rb", "class Till\n  def close\n  end\nend\n", "[resolved]-> " + kClose);
}

// `class: Door` is read where it stands, and the module around it is no part of the name that the
// specs ask by. Both modules stay: that one came or went would tell the specs too.
TEST_F(RubyFactoryEdits, AnAnswerFollowsAFactoryFromOneModuleToAnother) {
    const auto door = [](const std::string& space) {
        return "module " + space + "\n  class Door\n    def close\n    end\n  end\nend\n";
    };
    const auto factory_in = [](const std::string& home) {
        std::string out;
        for (const std::string space : {"A", "B"}) {
            out += "module " + space + "\n";
            out += space != home ? ""
                                 : "  FactoryBot.define do\n"
                                   "    factory :big, aliases: [:till], class: Door\n  end\n";
            out += "end\n";
        }
        return out;
    };
    start({{"app/a/door.rb", door("A")},
           {"app/b/door.rb", door("B")},
           {"spec/factories.rb", factory_in("A")}});
    step("spec/factories.rb", factory_in("B"), "[resolved]-> app/b/door.rb:B::Door::close");
    step("spec/factories.rb", factory_in("A"), "[resolved]-> app/a/door.rb:A::Door::close");
}

} // namespace
