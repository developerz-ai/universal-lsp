// Zeitwerk certainty requires one definition, not one preferred file.
#include "project.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {
using namespace ulsp::analysis;
using Files = std::map<std::string, std::string>;

std::string edges(const Files& files) {
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, files);
    return test::reference_edges(g);
}

void expect(const std::string& found, const std::string& line) {
    EXPECT_NE(found.find(line + "\n"), std::string::npos) << found;
}

const std::string kTarget = "module Foo\n  class Bar\n    def self.call; end\n  end\nend\n";
const std::string kUses = "module Foo\n  class Inferred\n    belongs_to :bar\n  end\nend\n"
                          "class Explicit\n  belongs_to :bar, class_name: 'Foo::Bar'\nend\n"
                          "class Caller\n  def run\n    Foo::Bar.call\n  end\nend\n";

TEST(RubyZeitwerk, EachUseIndependentlyResolvesToItsRailsTarget) {
    const auto found = edges({{"app/models/foo/bar.rb", kTarget},
                              {"app/models/bar.rb", "class Bar; end\n"},
                              {"app/models/uses.rb", kUses}});
    for (const auto* owner : {"Foo::Inferred", "Explicit"}) {
        expect(found, std::string("app/models/uses.rb:") + owner +
                          " -references[resolved]-> app/models/foo/bar.rb:Foo::Bar");
    }
    expect(found, "app/models/uses.rb:Caller::run -calls[resolved]-> "
                  "app/models/foo/bar.rb:Foo::Bar::call");
    expect(found, "app/models/uses.rb:Caller::run -references[resolved]-> "
                  "app/models/foo/bar.rb:Foo::Bar");
    EXPECT_EQ(found.find("-> app/models/bar.rb:Bar"), std::string::npos) << found;
}

TEST(RubyZeitwerk, ReopenedTargetsRemainCandidatesForEveryUse) {
    const auto found = edges({{"app/models/foo/bar.rb", kTarget},
                              {"extras.rb", kTarget},
                              {"app/models/uses.rb", kUses}});
    for (const auto* path : {"app/models/foo/bar.rb", "extras.rb"}) {
        for (const auto* owner : {"Foo::Inferred", "Explicit"}) {
            expect(found, std::string("app/models/uses.rb:") + owner +
                              " -references_candidate[heuristic of 2]-> " + path + ":Foo::Bar");
        }
        expect(found,
               std::string("app/models/uses.rb:Caller::run -calls_candidate[heuristic of 2]-> ") +
                   path + ":Foo::Bar::call");
    }
    for (const auto* owner : {"Foo::Inferred", "Explicit"}) {
        EXPECT_EQ(found.find(std::string(owner) + " -references[resolved]"), std::string::npos)
            << found;
    }
    EXPECT_EQ(found.find("-calls[resolved]"), std::string::npos) << found;
}

TEST(RubyZeitwerk, ReopenedGlobalBareConstantIsNotProven) {
    const auto found = edges({{"app/models/bar.rb", "class Bar; end\n"},
                              {"patch.rb", "class Bar; end\n"},
                              {"use.rb", "class Widget\n  belongs_to :bar\nend\n"}});
    for (const auto* path : {"app/models/bar.rb", "patch.rb"}) {
        expect(found, std::string("use.rb:Widget -references_candidate[heuristic of 2]-> ") + path +
                          ":Bar");
    }
    EXPECT_EQ(found.find("-references[resolved]"), std::string::npos) << found;
}

TEST(RubyZeitwerk, SingletonGlobalBareConstantIsProven) {
    expect(edges({{"app/models/bar.rb", "class Bar; end\n"},
                  {"use.rb", "class Widget\n  belongs_to :bar\nend\n"}}),
           "use.rb:Widget -references[resolved]-> app/models/bar.rb:Bar");
}

TEST(RubyZeitwerk, LocalConstantsIncludeWorkspaceReopenings) {
    for (const bool nested : {false, true}) {
        SCOPED_TRACE(nested);
        const std::string prefix = nested ? "module Foo\n" : "";
        const std::string suffix = nested ? "end\n" : "";
        const std::string home = nested ? "app/models/foo/bar.rb" : "app/models/bar.rb";
        const std::string qname = nested ? "Foo::Bar" : "Bar";
        const std::string owner = nested ? "Foo::Widget" : "Widget";
        const auto found = edges(
            {{home, prefix + "class Bar; end\nclass Widget\n  belongs_to :bar\nend\n" + suffix},
             {"patch.rb", prefix + "class Bar; end\n" + suffix}});
        for (const auto& path : {home, std::string("patch.rb")}) {
            expect(found, home + ":" + owner + " -references_candidate[heuristic of 2]-> " + path +
                              ":" + qname);
        }
        EXPECT_EQ(found.find("-references[resolved]"), std::string::npos) << found;
    }
}

TEST(RubyZeitwerk, LocalSingletonConstantIsProven) {
    expect(edges({{"app/models/bar.rb", "class Bar; end\nclass Widget\n  belongs_to :bar\nend\n"}}),
           "app/models/bar.rb:Widget -references[resolved]-> app/models/bar.rb:Bar");
}

TEST(RubyZeitwerk, EnclosingNamespaceRemainsProvenWhenReopened) {
    expect(edges({{"lib/rack/files.rb", "module Rack\nclass Files\ndef run; Rack; end\nend\nend\n"},
                  {"lib/rack/patch.rb", "module Rack; end\n"}}),
           "lib/rack/files.rb:Rack::Files::run -references[resolved]-> lib/rack/files.rb:Rack");
}

TEST(RubyZeitwerk, ExplicitTargetOverridesInferenceWithOtherOptions) {
    for (const auto* options :
         {"class_name: 'Foo::Bar', optional: true", "optional: true, class_name: 'Foo::Bar'",
          "class_name: 'Foo::Bar', inverse_of: :widget, optional: true"}) {
        SCOPED_TRACE(options);
        const auto found = edges(
            {{"app/models/foo/bar.rb", kTarget},
             {"app/models/bar.rb", "class Bar; end\n"},
             {"use.rb", std::string("class Widget\n  belongs_to :bar, ") + options + "\nend\n"}});
        expect(found, "use.rb:Widget -references[resolved]-> app/models/foo/bar.rb:Foo::Bar");
        EXPECT_EQ(found.find("-> app/models/bar.rb:Bar"), std::string::npos) << found;
    }
}
} // namespace
