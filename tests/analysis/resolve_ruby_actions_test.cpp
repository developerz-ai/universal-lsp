// A mailer's action: `UserMailer.welcome(user)` calls it on the class, and a `method_missing` of
// Action Mailer runs that of a new instance (plugin.lua `actions`, resolve/ruby_actions.cpp).
#include "edges_from.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string called(const std::string& body, const Files& more = {}) {
    Files files{
        {"config/application.rb", "module Shop\n  class Application\n  end\nend\n"},
        {"app/mailers/application_mailer.rb",
         "class ApplicationMailer < ActionMailer::Base\nend\n"},
        {"app/mailers/user_mailer.rb",
         "class UserMailer < ApplicationMailer\n  def welcome(user)\n  end\n\n"
         "  def self.digest\n  end\n\n  protected\n\n  def layout\n  end\n\n"
         "  private\n\n  def bye\n  end\nend\n"},
        {"app/models/card.rb", "class Card\n  def welcome\n  end\n  def self.with(x)\n"
                               "  end\nend\n"},
        {"app/models/cart.rb", "class Cart\n  def go(user)\n    " + body + "\n  end\nend\n"}};
    for (const auto& [path, text] : more) {
        files[path] = text;
    }
    return test::edges_from(files, "Cart::go");
}

const std::string kWelcome = "app/mailers/user_mailer.rb:UserMailer::welcome";

TEST(RubyActions, OneIsCalledOnTheClass) {
    for (const std::string body :
         {"UserMailer.welcome(user)", "UserMailer.welcome(user).deliver_later",
          "UserMailer.with(user: user).welcome(user)",
          "UserMailer.with(user: user).welcome(user).deliver_later(wait: 5)",
          "UserMailer\n      .with(user: user)\n      .welcome(user)\n      .deliver_now",
          "::UserMailer.welcome(user).deliver_later"}) {
        EXPECT_EQ(called(body), kWelcome) << body;
    }
    EXPECT_EQ(called("UserMailer.digest"), "app/mailers/user_mailer.rb:UserMailer::digest");
}

// A gem's mailer that is not indexed is a base by its name.
TEST(RubyActions, AGemsMailerIsABase) {
    EXPECT_EQ(called("DeviseMailer.confirm(user)",
                     {{"app/mailers/devise_mailer.rb",
                       "class DeviseMailer < Devise::Mailer\n  def confirm(user)\n  end\nend\n"}}),
              "app/mailers/devise_mailer.rb:DeviseMailer::confirm");
}

TEST(RubyActions, AnotherClassHasNone) {
    // No mailer: an instance's method is no answer on the class, as before.
    EXPECT_NE(called("Card.welcome"), "app/models/card.rb:Card::welcome");
    // What `with` of another class gives is not told.
    const auto other = called("Card.with(1).welcome");
    EXPECT_EQ(other.find("Card::welcome "), std::string::npos) << other;
    // Only a public one is an action.
    EXPECT_NE(called("UserMailer.bye"), "app/mailers/user_mailer.rb:UserMailer::bye");
    EXPECT_NE(called("UserMailer.layout"), "app/mailers/user_mailer.rb:UserMailer::layout");
}

// `protected(*NAMES)` may name any method, and makes none public; `public(*NAMES)` may.
TEST(RubyActions, AListOfNamesThatIsNotReadHidesWhatWasHidden) {
    const auto asks = [](const std::string& list) {
        return called(
            "CardMailer.secret(user)",
            {{"app/mailers/card_mailer.rb",
              "class CardMailer < ApplicationMailer\n  private def secret(user)\n  end\n  " + list +
                  "\nend\n"}});
    };
    const std::string secret = "app/mailers/card_mailer.rb:CardMailer::secret";
    EXPECT_NE(asks("private(*NAMES)"), secret);
    EXPECT_NE(asks("protected(*NAMES)"), secret);
    EXPECT_EQ(asks("public(*NAMES)"), secret);
}

/// `Shop::Notice.welcome`, of a class built on what `ApplicationMailer` is there.
std::string notice(const Files& more) {
    Files files{{"app/mailers/shop/notice.rb", "module Shop\n  class Notice < ApplicationMailer\n"
                                               "    def greet\n    end\n  end\nend\n"}};
    files.insert(more.begin(), more.end());
    return called("Shop::Notice.greet", files);
}

// `ApplicationMailer` is a name that an application gives. Where it has the class, what that is
// built on says whether it is Rails' mailer.
TEST(RubyActions, ABaseOfTheNameIsReadWhereItIsHere) {
    const std::string greet = "app/mailers/shop/notice.rb:Shop::Notice::greet";
    const std::string top = "app/mailers/application_mailer.rb";
    const std::string near = "app/mailers/shop/application_mailer.rb";
    const auto shops = [](const std::string& base) {
        return "module Shop\n  class ApplicationMailer" + base + "\n  end\nend\n";
    };
    EXPECT_EQ(notice({}), greet);
    EXPECT_EQ(notice({{top, ""}}), greet) << "an engine, whose application is not here";
    EXPECT_EQ(notice({{near, shops(" < ActionMailer::Base")}}), greet);
    EXPECT_NE(notice({{near, shops("")}}), greet);
    EXPECT_NE(notice({{near, shops(" < Postal::Letter")}}), greet);
    EXPECT_NE(notice({{top, "class ApplicationMailer < Postal::Letter\nend\n"}}), greet);
    EXPECT_NE(notice({{near, "module Shop\n  ApplicationMailer = Struct.new(:to)\nend\n"}}), greet);
    // Rails itself: the class is what the name says, whatever it is built on.
    EXPECT_EQ(
        notice({{"actionmailer/lib/action_mailer/base.rb",
                 "module ActionMailer\n  class Base < AbstractController::Base\n  end\nend\n"}}),
        greet);
}

} // namespace
