// A Ruby constant by its place in a program with an autoloader (Zeitwerk): the file its name
// spells, below a root (plugins/ruby/plugin.lua `autoload`, resolve/autoload.hpp).
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <optional>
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

const std::string kApplication = "module Till\n  class Application < Rails::Application\n"
                                 "  end\nend\n";
const std::string kInvoice = "class Invoice\n  def self.open\n  end\nend\n";
const std::string kProven = "app/closer.rb:Closer::run -references[resolved]-> ";
const std::string kGuess = "app/closer.rb:Closer::run -references_candidate[heuristic of ";

/// An application, and in it a use of `Invoice`, which modules have others of.
Files app(const Files& more = {}) {
    Files out{{"config/application.rb", kApplication},
              {"app/closer.rb", "class Closer\n  def run\n    Invoice.open\n  end\nend\n"},
              {"lib/admin.rb", "module Admin\n  class Invoice\n  end\nend\n"},
              {"lib/ledger.rb", "module Ledger\n  Invoice = 3\nend\n"}};
    for (const auto& [path, text] : more) {
        out.insert_or_assign(path, text);
    }
    return out;
}

/// The same below `directory`.
Files under(const std::string& directory, const Files& files) {
    Files out;
    for (const auto& [path, text] : files) {
        out.emplace(directory + path, text);
    }
    return out;
}

// `Invoice` outside of `Admin` and `Ledger` is neither's: Ruby asks the top level, and there it
// is the one in the file its name spells.
TEST(RubyAutoload, AConstantAtItsPlaceIsProvenWhateverModulesHaveOneOfItsName) {
    const auto found = edges(app({{"app/models/invoice.rb", kInvoice}}));
    expect(found, kProven + "app/models/invoice.rb:Invoice");
    expect(found,
           "app/closer.rb:Closer::run -calls[resolved]-> app/models/invoice.rb:Invoice::open");
    expect_none(found, "Closer::run -references_candidate");
}

TEST(RubyAutoload, HoweverManyModulesHaveOne) {
    auto files = app({{"app/models/invoice.rb", kInvoice}});
    for (int i = 0; i < 200; ++i) {
        const auto n = std::to_string(i);
        files["lib/m" + n + ".rb"] = "module M" + n + "\n  class Invoice\n  end\nend\n";
    }
    expect(edges(files), kProven + "app/models/invoice.rb:Invoice");
}

// Elsewhere it may be anything's: a script, a patch of a gem's class.
TEST(RubyAutoload, AnywhereElseItStaysAGuess) {
    for (const std::string path :
         {"config/initializers/invoice.rb", "app/models/bill.rb", "app/models/old/invoice.rb",
          "app/models/invoice.rake", "script/invoice.rb", "app/invoice/record.rb",
          "app/models/invoice_item.rb", "app/models/in.rb"}) {
        SCOPED_TRACE(path);
        const auto found = edges(app({{path, kInvoice}}));
        expect(found, kGuess + "3]-> " + path + ":Invoice"); // or of a module's
        expect_none(found, kProven);
    }
    auto files = app({{"app/models/invoice.rb", kInvoice}});
    files.erase("config/application.rb"); // no program that autoloads
    expect(edges(files), kGuess + "3]-> app/models/invoice.rb:Invoice");
}

TEST(RubyAutoload, OfTwoPlacesNeitherIsProven) {
    for (const std::string other :
         {"app/services/invoice.rb", "app/models/concerns/invoice.rb", "lib/invoice.rb"}) {
        SCOPED_TRACE(other);
        const auto found = edges(app({{"app/models/invoice.rb", kInvoice}, {other, kInvoice}}));
        expect(found, kGuess + "4]-> app/models/invoice.rb:Invoice"); // the two modules' too
        expect(found, kGuess + "4]-> " + other + ":Invoice");
        expect_none(found, kProven);
    }
}

// A class and a module of one name are two programs': a script that is run alone has its own. The
// one that is autoloaded is the application's; by the load path either may be.
TEST(RubyAutoload, AModuleOfTheNameIsAnotherProgramsNextToTheHome) {
    const Files script{{"script/count.rb", "module Invoice\nend\nInvoice\n"}};
    auto files = script;
    files.emplace("app/models/invoice.rb", kInvoice);
    const auto found = edges(app(files));
    expect(found, kProven + "app/models/invoice.rb:Invoice");
    expect(found, "script/count.rb -references[resolved]-> script/count.rb:Invoice");
    auto loaded = script;
    loaded.emplace("lib/invoice.rb", kInvoice);
    expect_none(edges(app(loaded)), kProven);
}

// The file of `Invoice::Line` opens Invoice to stand in it, as a test does to add to it: what
// is meant is the class, at its place.
TEST(RubyAutoload, AFileThatOpensAClassAgainIsNoSecondPlace) {
    const auto found =
        edges(app({{"app/models/invoice.rb", kInvoice},
                   {"app/models/invoice/line.rb", "class Invoice\n  class Line\n  end\nend\n"},
                   {"app/lines.rb", "class Lines\n  def run\n    Invoice::Line\n  end\nend\n"}}));
    expect(found, kProven + "app/models/invoice.rb:Invoice");
    expect(found, "app/lines.rb:Lines::run -references[resolved]-> "
                  "app/models/invoice/line.rb:Invoice::Line");
}

// `Shop::Order`, opened by each file of what is in it.
TEST(RubyAutoload, APathNamesTheOneAtItsPlace) {
    const std::string use = "class Orders\n  def run\n    Shop::Order.open\n  end\nend\n";
    const auto files = [&](const std::string& home) {
        return Files{{"config/application.rb", kApplication},
                     {home, "module Shop\n  class Order\n    def self.open\n    end\n  end\nend\n"},
                     {"app/models/shop/order/line.rb",
                      "module Shop\n  class Order\n    class Line\n    end\n  end\nend\n"},
                     {"app/orders.rb", use}};
    };
    expect(
        edges(files("app/models/shop/order.rb")),
        "app/orders.rb:Orders::run -references[resolved]-> app/models/shop/order.rb:Shop::Order");
    expect_none(edges(files("app/models/order.rb")), "Orders::run -references[resolved]-> "
                                                     "app/models/order.rb:Shop::Order\n");
}

TEST(RubyAutoload, ConcernsAreARootOfTheirOwn) {
    const std::string use = "class Closer\n  def run\n    Billable\n  end\nend\n";
    const std::string other = "module Admin\n  module Billable\n  end\nend\n";
    const auto files = [&](const std::string& name) {
        return app({{"app/models/concerns/billable.rb", "module " + name + "\nend\n"},
                    {"lib/admin.rb", other},
                    {"app/closer.rb", use}});
    };
    expect(edges(files("Billable")), kProven + "app/models/concerns/billable.rb:Billable");
}

// The capitals are the file's own to say: Zeitwerk refuses one that defines something else.
TEST(RubyAutoload, TheFileSaysHowItsConstantIsSpelled) {
    const std::map<std::string, std::string> names{
        {"HTMLParser", "html_parser"},       {"OAuthToken", "oauth_token"},
        {"OpenAPIClient", "openapi_client"}, {"HtmlParser", "html_parser"},
        {"S3Upload", "s3_upload"},           {"PDF", "pdf"}};
    for (const auto& [name, file] : names) {
        SCOPED_TRACE(name);
        const auto path = "app/services/" + file + ".rb";
        const auto found = edges(app(
            {{path, "class " + name + "\nend\n"},
             {"lib/admin.rb", "module Admin\n  class " + name + "\n  end\nend\n"},
             {"app/closer.rb", "class Closer\n  def run\n    " + name + ".new\n  end\nend\n"}}));
        expect(found, "app/closer.rb:Closer::run -instantiates[resolved]-> " + path + ":" + name);
    }
}

// Ruby's order: the nesting, the ancestors, and only then the top level.
TEST(RubyAutoload, WhatIsNearerComesFirst) {
    const auto with = [](const std::string& closer, const Files& more = {}) {
        auto files = app({{"app/models/invoice.rb", kInvoice}, {"app/closer.rb", closer}});
        files.insert(more.begin(), more.end());
        return edges(files);
    };
    const std::string body = "  def run\n    Invoice.open\n  end\nend\n";
    expect(with("module Admin\n  class Closer\n" + body + "end\n"),
           "app/closer.rb:Admin::Closer::run -references[resolved]-> lib/admin.rb:Admin::Invoice");
    expect(with("class Closer\n  include Admin\n" + body), kProven + "lib/admin.rb:Admin::Invoice");
    expect_none(with("class Closer\n  include Admin if ENV['X']\n" + body), kProven);
    // `class Admin::Closer` does not stand in Admin.
    expect(with("class Admin::Closer\n" + body),
           "app/closer.rb:Admin::Closer::run -references[resolved]-> "
           "app/models/invoice.rb:Invoice");
    // A base of which there are two, one of which has an Invoice.
    const Files bases{
        {"lib/a.rb", "module A\n  class Base\n    class Invoice\n    end\n  end\nend\n"},
        {"lib/b.rb", "module B\n  class Base\n  end\nend\n"}};
    expect_none(with("class Closer < Base\n" + body, bases), kProven);
}

// A constant of the application may be hidden by one of a gem, which is not indexed.
TEST(RubyAutoload, WhatALibraryMayHaveIsNoProof) {
    const std::string closer = "module Billing\n  class Closer\n    def run\n      Invoice.open\n"
                               "    end\n  end\nend\n";
    const std::string proven = "app/closer.rb:Billing::Closer::run -references[resolved]-> "
                               "app/models/invoice.rb:Invoice";
    const auto with = [&](const std::string& gemfile, Files more = {}) {
        more.insert({{"app/models/invoice.rb", kInvoice}, {"app/closer.rb", closer}});
        more.emplace("Gemfile", "source 'https://rubygems.org'\n" + gemfile);
        return edges(app(more));
    };
    expect(with("gem 'stripe'\n"), proven);
    for (const std::string gem : {"gem 'billing'\n", "gem \"billing-ruby\", '~> 2'\n",
                                  "group :test do\n  gem 'ruby-billing'\nend\n"}) {
        SCOPED_TRACE(gem);
        expect_none(with(gem), "Billing::Closer::run -references[resolved]");
        expect_none(with(gem), "Billing::Closer::run -calls[resolved]");
        // Nor where no module of the workspace has one of its name.
        auto alone = app({{"app/models/invoice.rb", kInvoice}, {"app/closer.rb", closer}});
        alone.erase("lib/admin.rb");
        alone.erase("lib/ledger.rb");
        expect(edges(alone), proven);
        alone.emplace("Gemfile", gem);
        expect_none(edges(alone), "Billing::Closer::run -references[");
        expect_none(edges(alone), "Billing::Closer::run -calls[");
    }
    // The class itself: Zeitwerk leaves a file out whose constant is there already.
    expect_none(with("gem 'invoice'\n"), "Billing::Closer::run -references[resolved]");
    expect(with("gem 'invoice-pdf'\n"), proven);
    // `gem "billing-ruby"` need not define a Billing: where one has a file here, it is that.
    const Files own{{"app/models/billing.rb", "module Billing\nend\n"}};
    expect(with("gem 'billing-ruby'\n", own), proven);
    expect_none(with("gem 'billing'\n", own), "Billing::Closer::run -references[resolved]");
    // What a page shows is asked for by nobody.
    expect(with("", {{"UPGRADE.md", "# Upgrade\n\n```ruby\ngem 'billing'\n```\n"}}), proven);
    // The repository of `billing` itself, with one that adds to it.
    const Files itself{{"billing.gemspec", "Gem::Specification.new\n"}};
    expect(with("gem 'billing-ruby'\n", itself), proven);
    // An engine of this repository is asked for as a gem is, and is all here.
    expect(with("gem 'billing', path: 'engines/billing'\n",
                {{"engines/billing/billing.gemspec", "Gem::Specification.new do |s|\nend\n"}}),
           proven);
}

/// `lib/invoice.rb` in an application whose settings say `line`.
std::string with_setting(const std::string& path, const std::string& line) {
    return edges(app({{"lib/invoice.rb", kInvoice}, {path, line}}));
}

TEST(RubyAutoload, LibIsARootWhereTheApplicationSaysSo) {
    const auto proven = kProven + "lib/invoice.rb:Invoice";
    const auto configured = [](const std::string& line) {
        return "module Till\n  class Application < Rails::Application\n    " + line +
               "\n  end\nend\n";
    };
    for (const std::string line :
         {"config.autoload_lib", "config.autoload_lib(ignore: %w[assets tasks])",
          "config.autoload_lib_once(ignore: ['assets'])",
          "config.autoload_paths << Rails.root.join('lib')",
          "config.autoload_paths << Rails.root.join('lib').to_s",
          "config.autoload_paths << \"#{config.root}/lib\"",
          "config.autoload_paths << File.join(Rails.root, 'lib')",
          "config.eager_load_paths += %W[#{config.root}/lib]",
          "config.autoload_paths += [Rails.root.join('lib')]",
          "config.autoload_once_paths.push(\"#{root}/lib/\")"}) {
        SCOPED_TRACE(line);
        expect(with_setting("config/application.rb", configured(line)), proven);
    }
    for (const std::string line :
         {"config.time_zone = 'lib'", "config.autoload_lib(ignore: %w[invoice.rb])",
          "config.autoload_paths << Rails.root.join('extras')",
          "config.autoload_paths << Rails.root.join('lib', 'extras')",
          "config.autoload_paths += Dir[Rails.root.join('lib', '**')]",
          "config.assets_paths << Rails.root.join('lib')"}) {
        SCOPED_TRACE(line);
        expect_none(with_setting("config/application.rb", configured(line)), kProven);
    }
    expect(with_setting("config/environments/test.rb",
                        "Rails.application.configure do\n"
                        "  config.autoload_paths << Rails.root.join('lib')\nend\n"),
           proven);
    // Two names, one directory.
    const auto nested =
        edges(app({{"lib/extras/invoice.rb", kInvoice},
                   {"config/application.rb", configured("config.autoload_paths << "
                                                        "Rails.root.join('lib', 'extras')")}}));
    expect(nested, kProven + "lib/extras/invoice.rb:Invoice");
}

// Each has roots of its own, and one program is all of them.
TEST(RubyAutoload, EnginesAndPacksArePartsOfTheApplication) {
    const Files marks{{"parts/till/till.gemspec", "Gem::Specification.new do |s|\nend\n"},
                      {"parts/till/package.yml", "enforce_dependencies: true\n"},
                      {"parts/till/lib/till/engine.rb",
                       "module Till\n  class Engine < Rails::Engine\n  end\nend\n"}};
    for (const auto& [mark, text] : marks) {
        SCOPED_TRACE(mark);
        const auto found =
            edges(app({{mark, text}, {"parts/till/app/models/invoice.rb", kInvoice}}));
        expect(found, kProven + "parts/till/app/models/invoice.rb:Invoice");
    }
    // A fixture of an application is none of it.
    const auto found = edges(app({{"spec/fixtures/app/models/invoice.rb", kInvoice}}));
    expect_none(found, kProven);
    // What an engine sets is of its own directory.
    const auto engine = edges(app({{"parts/till/lib/till/engine.rb",
                                    "module Till\n  class Engine < Rails::Engine\n"
                                    "    config.autoload_paths << root.join('lib')\n  end\nend\n"},
                                   {"parts/till/lib/invoice.rb", kInvoice}}));
    expect(engine, kProven + "parts/till/lib/invoice.rb:Invoice");
}

TEST(RubyAutoload, TwoApplicationsOfOneRepositoryAreTwoPrograms) {
    const auto one = app({{"app/models/invoice.rb", kInvoice}});
    auto files = under("shop/", one);
    files.merge(under("back/", one));
    const auto found = edges(files);
    for (const std::string each : {"shop/", "back/"}) {
        expect(found, each + "app/closer.rb:Closer::run -references[resolved]-> " + each +
                          "app/models/invoice.rb:Invoice");
    }
    // A script beside them runs neither for certain.
    files.emplace("tools/count.rb", "class Count\n  def run\n    Invoice\n  end\nend\n");
    expect_none(edges(files), "Count::run -references[");
    // One in the other is no part of it: the application an engine is tested in.
    auto dummy = app({{"app/models/invoice.rb", kInvoice}});
    dummy.merge(under("spec/dummy/", {{"config/application.rb", kApplication},
                                      {"app/count.rb", "class Count\n  def run\n    Invoice\n"
                                                       "  end\nend\n"}}));
    expect_none(edges(dummy), "Count::run -references[");
}

// What makes a file a constant's place comes, goes and changes: the answers are those of a
// graph that has read it all at once.
TEST(RubyAutoload, AnAnswerFollowsTheFilesItIsMadeOf) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    auto files = app({{"app/models/invoice.rb", kInvoice}});
    files.erase("config/application.rb");
    test::load(g, files);
    const auto proven = kProven + "app/models/invoice.rb:Invoice\n";
    const auto step = [&](const std::string& path, const std::optional<std::string>& text,
                          bool sure) {
        SCOPED_TRACE(path + ": " + text.value_or("removed"));
        if (text) {
            files.insert_or_assign(path, *text);
            test::feed(g, path, *text);
        } else {
            files.erase(path);
            g.remove(path);
        }
        g.settle();
        const auto now = test::reference_edges(g);
        EXPECT_EQ(now, edges(files));
        EXPECT_EQ(now.find(proven) != std::string::npos, sure) << now;
    };
    step("README.rb", "x = 1\n", false);
    step("config/application.rb", kApplication, true);
    step("Gemfile", "gem 'closer'\n", false); // whose Closer may have an Invoice
    step("Gemfile", "gem 'invoice'\n", false);
    step("Gemfile", "gem 'invoices'\n", true);
    step("lib/invoice.rb", kInvoice, false);
    step("lib/invoice.rb", std::nullopt, true);
    step("app/models/invoice.rb", std::nullopt, false);
    step("app/models/invoice.rb", kInvoice, true);
    step("Gemfile", std::nullopt, true);
    step("config/application.rb", std::nullopt, false);
    // A setting, in a file whose definitions stay as they are.
    step("app/models/invoice.rb", std::nullopt, false);
    step("config/application.rb", kApplication, false);
    const auto lib = kProven + "lib/invoice.rb:Invoice\n";
    step("lib/invoice.rb", kInvoice, false);
    EXPECT_EQ(test::reference_edges(g).find(lib), std::string::npos);
    step("config/application.rb", kApplication + "Rails.application.config.autoload_lib\n", false);
    EXPECT_NE(test::reference_edges(g).find(lib), std::string::npos);
    step("config/application.rb", kApplication, false);
    EXPECT_EQ(test::reference_edges(g).find(lib), std::string::npos);
    // Nothing but a string is another, as long as the one before.
    const auto paths = [&](const std::string& directory) {
        return kApplication + "config.autoload_paths << '" + directory + "'\n";
    };
    step("config/application.rb", paths("lab"), false);
    EXPECT_EQ(test::reference_edges(g).find(lib), std::string::npos);
    step("config/application.rb", paths("lib"), false);
    EXPECT_NE(test::reference_edges(g).find(lib), std::string::npos);
}

} // namespace
