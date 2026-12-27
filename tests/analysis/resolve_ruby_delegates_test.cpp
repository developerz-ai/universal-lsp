// A method that a call writes: `delegate :total, to: :cart` of Active Support
// and Forwardable's `def_delegators :@cart, :total`
// (extract/ruby_delegates.cpp). It is one of its class, and calls the one it
// hands on to.
#include "edges_from.hpp"

#include <gtest/gtest.h>

#include <map>
#include <sstream>
#include <string>

namespace {

using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

/// An Order with `lines`, whose cart is a Cart by its association; `Tray` has
/// the same methods.
Files shop(const std::string& lines, const Files& more = {}) {
    Files out{
        {"config/application.rb", "module Shop\n  class Application\n  end\nend\n"},
        {"app/models/application_record.rb", "class ApplicationRecord < ActiveRecord::Base\nend\n"},
        {"app/models/cart.rb", "class Cart < ApplicationRecord\n  def total\n  end\n  def tax\n"
                               "  end\nend\n"},
        {"app/models/tray.rb", "class Tray\n  def total\n  end\n  def tax\n  end\nend\n"},
        {"app/models/order.rb", "class Order < ApplicationRecord\n" + lines + "end\n"},
        {"app/models/use.rb", "class Use\n  def go\n    Order.new.total\n  end\n"
                              "  def tax\n    Order.new.cart_tax\n  end\nend\n"}};
    for (const auto& [path, text] : more) {
        out[path] = text;
    }
    return out;
}

const std::string kTotal = "app/models/cart.rb:Cart::total";
const std::string kTax = "app/models/cart.rb:Cart::tax";
const std::string kOwn = "app/models/order.rb:Order::total";

TEST(RubyDelegates, OneIsAMethodThatCallsTheOther) {
    const auto files = shop("  belongs_to :cart\n  delegate :total, :tax, to: :cart\n");
    EXPECT_EQ(test::edges_from(files, "Use::go"), kOwn);
    EXPECT_EQ(test::edges_from(files, "Order::total"), kTotal);
    EXPECT_EQ(test::edges_from(files, "Order::tax"), kTax);
}

TEST(RubyDelegates, TheOptionsSayHowItIsCalled) {
    for (const std::string options :
         {"to: :cart, prefix: true", "to: :cart, allow_nil: true, prefix: true",
          "prefix: :cart, to: :cart", "prefix: 'cart', to: 'cart'",
          ":to => :cart, :prefix => true"}) {
        const auto files = shop("  belongs_to :cart\n  delegate :total, :tax, " + options + "\n");
        EXPECT_EQ(test::edges_from(files, "Order::cart_total"), kTotal) << options;
        EXPECT_EQ(test::edges_from(files, "Use::tax"), "app/models/order.rb:Order::cart_tax")
            << options;
    }
    for (const std::string text : {"'true'", ":true"}) { // a word as any other
        const auto files =
            shop("  belongs_to :cart\n  delegate :total, to: :cart, prefix: " + text + "\n");
        EXPECT_EQ(test::edges_from(files, "Order::true_total"), kTotal) << text;
    }
    const auto plain = shop("  belongs_to :cart\n  delegate :total, to: :cart, prefix: false\n");
    EXPECT_EQ(test::edges_from(plain, "Order::total"), kTotal);
    const auto hidden = shop("  belongs_to :cart\n  delegate :total, to: :cart, private: true\n");
    EXPECT_EQ(test::edges_from(hidden, "Order::total"), kTotal);
    const auto facts = test::extract("ruby", hidden.at("app/models/order.rb"));
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if (facts.str(facts.defs.name[d]) == "total") {
            EXPECT_EQ(facts.defs.visibility[d], extract::Visibility::private_);
        }
    }
}

TEST(RubyDelegates, TheAssociationSaysTheClass) {
    for (const std::string has :
         {"belongs_to :cart", "has_one :cart", "belongs_to :cart, optional: true",
          "belongs_to :cart, class_name: \"Cart\""}) {
        const auto files = shop("  " + has + "\n  delegate :total, to: :cart\n");
        EXPECT_EQ(test::edges_from(files, "Order::total"), kTotal) << has;
    }
    const auto named = shop("  has_one :basket, class_name: 'Cart'\n"
                            "  delegate :total, to: :basket\n");
    EXPECT_EQ(test::edges_from(named, "Order::total"), kTotal);
}

TEST(RubyDelegates, AnUnknownOneIsAGuess) {
    const std::string either = kTotal + "? app/models/tray.rb:Tray::total?";
    for (const std::string lines :
         {"  delegate :total, to: :cart\n", "  attr_reader :cart\n  delegate :total, to: :cart\n",
          "  has_many :carts\n  delegate :total, to: :carts\n",
          "  delegate :total, to: 'cart.inner'\n"}) {
        const auto found = test::edges_from(shop(lines), "Order::total");
        EXPECT_EQ(found, either) << lines;
    }
}

TEST(RubyDelegates, ToWhatElseHasAName) {
    const Files more{{"app/models/config.rb", "class Config\n  def self.total\n  end\nend\n"}};
    EXPECT_EQ(test::edges_from(shop("  delegate :total, to: 'Config'\n", more), "Order::total"),
              "app/models/config.rb:Config::total");
    EXPECT_EQ(test::edges_from(shop("  delegate :total, to: :class\n  def self.total\n  end\n"),
                               "Order::total"),
              "app/models/order.rb:Order::total");
    EXPECT_EQ(test::edges_from(shop("  def initialize\n    @cart = Cart.new\n  end\n"
                                    "  delegate :total, to: :@cart\n"),
                               "Order::total"),
              kTotal);
    EXPECT_EQ(test::edges_from(shop("  delegate :total, to: :cart\n  def cart\n    Cart.new\n"
                                    "  end\n"),
                               "Order::total"),
              kTotal);
}

TEST(RubyDelegates, Forwardable) {
    const auto handing_on = [](const std::string& line) {
        return shop("  extend Forwardable\n  def initialize\n    @cart = Cart.new\n  end\n  " +
                    line + "\n");
    };
    for (const std::string line :
         {"def_delegators :@cart, :total, :tax", "def_delegator :@cart, :total",
          "def_instance_delegators :@cart, :total", "delegate [:total, :tax] => :@cart",
          "delegate :total => :@cart", "instance_delegate [:total] => :@cart"}) {
        const auto files = handing_on(line);
        EXPECT_EQ(test::edges_from(files, "Order::total"), kTotal) << line;
        EXPECT_EQ(test::edges_from(files, "Use::go"), kOwn) << line;
    }
    const auto other = handing_on("def_delegator :@cart, :tax, :total");
    EXPECT_EQ(test::edges_from(other, "Order::total"), kTax);
    EXPECT_EQ(test::edges_from(other, "Order::tax"), "");
}

// `delegate` of something else says nobody to hand on to, and defines nothing.
TEST(RubyDelegates, AnotherCallOfTheNameIsNone) {
    for (const std::string line :
         {"delegate :total", "delegate :total, from: :cart", "job.delegate :total, to: :cart",
          "delegates :total, to: :cart", "def_delegators :total"}) {
        const auto files = shop("  belongs_to :cart\n  " + line + "\n");
        EXPECT_NE(test::edges_from(files, "Use::go"), kOwn) << line;
    }
}

// In a module the class is whoever takes it in: nothing says what `cart` is
// there.
TEST(RubyDelegates, OfAModuleIsAGuess) {
    const Files more{
        {"app/models/concerns/billed.rb", "module Billed\n  delegate :total, to: :cart\nend\n"}};
    EXPECT_EQ(test::edges_from(shop("", more), "Billed::total"),
              kTotal + "? app/models/tray.rb:Tray::total?");
}

} // namespace
