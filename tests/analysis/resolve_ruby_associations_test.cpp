// The class of a Rails association, which no constant in the code names: `has_many :lines` is
// of a Line, `class_name: "Shop::Line"` of that (plugins/ruby `associations`,
// resolve/ruby_associations.cpp).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << line << "\n in\n" << found;
}

void expect_none(const std::string& found, const std::string& part) {
    EXPECT_EQ(found.find(part), std::string::npos) << part << "\n in\n" << found;
}

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

/// An application whose `Order` says `line`, beside the models `more`.
Files shop(const std::string& line, const Files& more) {
    Files out{
        {"config/application.rb", "module Shop\n  class Application\n  end\nend\n"},
        {"app/models/application_record.rb", "class ApplicationRecord < ActiveRecord::Base\nend\n"},
        {"app/models/order.rb", "class Order < ApplicationRecord\n  " + line + "\nend\n"}};
    out.insert(more.begin(), more.end());
    return out;
}

std::string model(const std::string& name) {
    return "class " + name + " < ApplicationRecord\nend\n";
}

const std::string kOf = "app/models/order.rb:Order -type_of[resolved]-> ";

TEST(RubyAssociations, TheNameOfOneIsItsClass) {
    const std::map<std::string, std::pair<std::string, std::string>> named{
        {"belongs_to :customer", {"Customer", "customer"}},
        {"belongs_to :customer, optional: true", {"Customer", "customer"}},
        {"has_one :line_item, dependent: :destroy", {"LineItem", "line_item"}},
        {"has_many :line_items", {"LineItem", "line_item"}},
        {"has_many :line_items, -> { order(:id) }, inverse_of: :order", {"LineItem", "line_item"}},
        {"has_and_belongs_to_many :categories", {"Category", "category"}},
        {"has_many :people", {"Person", "person"}},
        {"has_many :addresses", {"Address", "address"}},
        {"has_one :address", {"Address", "address"}},
        {"has_many :statuses", {"Status", "status"}},
        {"has_many :user_statuses", {"UserStatus", "user_status"}},
        {"has_many :movies", {"Movie", "movie"}},
        {"has_many :boxes", {"Box", "box"}},
        {"has_many :taxes", {"Tax", "tax"}},
        {"has_many :invoices", {"Invoice", "invoice"}},
        {"has_many :analyses", {"Analysis", "analysis"}},
        {"has_many :media", {"Medium", "medium"}},
        {"has_many :series", {"Series", "series"}},
        {"has_many :keys", {"Key", "key"}},
        {"has_one :news", {"News", "news"}}};
    for (const auto& [line, of] : named) {
        SCOPED_TRACE(line);
        const auto path = "app/models/" + of.second + ".rb";
        expect(edges(shop(line, {{path, model(of.first)}})), kOf + path + ":" + of.first);
    }
}

TEST(RubyAssociations, AClassNameSaysItWhole) {
    const Files models{{"app/models/user.rb", model("User")},
                       {"app/models/owner.rb", model("Owner")},
                       {"app/models/admin/user.rb",
                        "module Admin\n  class User < ApplicationRecord\n  end\nend\n"}};
    const std::map<std::string, std::string> named{
        {"belongs_to :owner, class_name: 'User'", "app/models/user.rb:User"},
        {"belongs_to :owner, class_name: \"::User\"", "app/models/user.rb:User"},
        {"belongs_to :owner, :class_name => 'User'", "app/models/user.rb:User"},
        {"has_many :owners, foreign_key: :of, class_name: 'Admin::User'",
         "app/models/admin/user.rb:Admin::User"}};
    for (const auto& [line, to] : named) {
        SCOPED_TRACE(line);
        const auto found = edges(shop(line, models));
        expect(found, kOf + to);
        expect_none(found, "-> app/models/owner.rb"); // what `:owner` alone would be of
    }
    // One written as a constant is a use of that, and says as much of the name.
    const auto found = edges(shop("belongs_to :owner, class_name: User.name", models));
    expect(found, "app/models/order.rb:Order -references[resolved]-> app/models/user.rb:User");
    expect_none(found, "-> app/models/owner.rb");
}

// Of these the name says nothing for certain, and nothing is said.
TEST(RubyAssociations, OneThatNamesNoClassHasNone) {
    const Files models{{"app/models/tag.rb", model("Tag")}};
    for (const std::string line :
         {"has_many :tags, through: :taggings", "belongs_to :tag, polymorphic: true",
          "with_options class_name: 'Label' do\n    has_many :tags\n  end",
          "with_options(through: :taggings) { has_many :tags }", "has_many :\"tag s\"",
          "validates :tag, presence: true", "other.has_many :tags", "has_many :labels"}) {
        SCOPED_TRACE(line);
        expect_none(edges(shop(line, models)), "Order -type_of");
        expect_none(edges(shop(line, models)), "-> app/models/tag.rb");
    }
    expect(edges(shop("with_options dependent: :destroy do\n    has_many :tags\n  end", models)),
           kOf + "app/models/tag.rb:Tag");
}

// Active Record looks from the model's whole name outward, whatever stands around the class.
TEST(RubyAssociations, TheClassIsLookedForFromTheModelsNameOutward) {
    const std::string line = "  has_many :lines\nend\n";
    Files files{
        {"app/models/application_record.rb", "class ApplicationRecord < ActiveRecord::Base\nend\n"},
        {"config/application.rb", "module App\nend\n"},
        {"app/models/shop/order.rb", "class Shop::Order < ApplicationRecord\n" + line},
        {"app/models/line.rb", model("Line")}};
    const std::string of = "app/models/shop/order.rb:Shop::Order -type_of[resolved]-> ";
    expect(edges(files), of + "app/models/line.rb:Line");
    files["app/models/shop/line.rb"] =
        "module Shop\n  class Line < ApplicationRecord\n  end\nend\n";
    expect(edges(files), of + "app/models/shop/line.rb:Shop::Line");
    files["app/models/shop/order/line.rb"] = "class Shop::Order::Line < ApplicationRecord\nend\n";
    expect(edges(files), of + "app/models/shop/order/line.rb:Shop::Order::Line");
}

// A class of the name that Rails gives it, and another library's.
TEST(RubyAssociations, AnApplicationRecordOfAnotherLibraryIsNoModel) {
    const Files line{{"app/models/line.rb", model("Line")}};
    auto files = shop("has_many :lines", line);
    files["app/models/application_record.rb"] = "class ApplicationRecord < Sequel::Model\nend\n";
    expect_none(edges(files), kOf);
    files["app/models/application_record.rb"] = ""; // not here: what it is called says it
    expect(edges(files), kOf + "app/models/line.rb:Line");
}

// `has_many` is a word of others too: a serializer's, of what the object it is given returns.
TEST(RubyAssociations, InNoModelItIsAGuess) {
    const std::string line = "  has_many :lines\nend\n";
    const auto with = [&](const std::string& head, const Files& more = {}) {
        Files files = more;
        files.insert({{"app/models/line.rb", model("Line")}, {"app/a.rb", head + "\n" + line}});
        return edges(files);
    };
    for (const std::string head : {"class A < ActiveModel::Serializer", "class A", "module A"}) {
        SCOPED_TRACE(head);
        const auto found = with(head);
        expect(found, "app/a.rb:A -references_candidate[heuristic of 1]-> app/models/line.rb:Line");
        expect_none(found, "A -type_of");
    }
    for (const std::string head : {"class A < ApplicationRecord", "class A < ActiveRecord::Base",
                                   "class A < B", "class A < ::ActiveRecord::Base"}) {
        SCOPED_TRACE(head);
        expect(with(head, {{"app/b.rb", "class B < ApplicationRecord\nend\n"}}),
               "app/a.rb:A -type_of[resolved]-> app/models/line.rb:Line");
    }
    // The superclass is written where the class is opened first.
    expect(with("class A", {{"app/again.rb", "class A < ApplicationRecord\nend\n"}}),
           "app/a.rb:A -type_of[resolved]-> app/models/line.rb:Line");
}

TEST(RubyAssociations, TwoOfTheClassAreTwoCandidates) {
    const auto found = edges(shop("has_many :lines", {{"app/models/line.rb", model("Line")},
                                                      {"app/old/line.rb", model("Line")}}));
    expect_none(found, "Order -type_of");
    expect(found, "app/models/order.rb:Order -references_candidate[heuristic of 2]-> "
                  "app/old/line.rb:Line");
}

TEST(RubyAssociations, AnAcronymIsTheProjectsToSay) {
    const Files models{{"app/models/http_request.rb", model("HTTPRequest")},
                       {"config/initializers/inflections.rb",
                        "ActiveSupport::Inflector.inflections(:en) do |inflect|\n"
                        "  inflect.acronym 'HTTP'\nend\n"}};
    expect(edges(shop("has_many :http_requests", models)),
           kOf + "app/models/http_request.rb:HTTPRequest");
}

TEST(RubyAssociations, AnAnswerFollowsTheModelsAndTheSettings) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    auto files = shop("has_many :http_requests", {});
    test::load(g, files);
    const auto step = [&](const std::string& path, const std::string& text, bool of) {
        SCOPED_TRACE(path + ": " + text);
        files.insert_or_assign(path, text);
        test::feed(g, path, text);
        g.settle();
        const auto now = test::reference_edges(g);
        EXPECT_EQ(now, edges(files));
        EXPECT_EQ(now.find("Order -type_of[") != std::string::npos, of) << now;
    };
    step("app/models/http_request.rb", model("HTTPRequest"), false);
    step("config/initializers/inflections.rb", "inflect.acronym 'HTTP'\n", true);
    step("config/initializers/inflections.rb", "inflect.acronym 'HTML'\n", false);
    step("app/models/http_request.rb", model("HttpRequest"), true);
    step("app/models/application_record.rb", "class ApplicationRecord < Hash\nend\n", false);
    step("app/models/application_record.rb", "class ApplicationRecord < ActiveRecord::Base\nend\n",
         true);
    step("app/models/order.rb", "class Order < Base\n  has_many :http_requests\nend\n", false);
    step("app/models/base.rb", "class Base < ApplicationRecord\nend\n", true);
    step("app/models/base.rb", "class Base < Hash\nend\n", false);
}

} // namespace
