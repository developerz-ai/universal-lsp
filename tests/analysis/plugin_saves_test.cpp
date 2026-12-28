// Every construct that an official plugin has a sample of (tests/plugins/), saved, started from
// and changed: what a saved file adds to a table that nobody thought of is refused when it is
// read, or missed. The sample as a file, shown in the fence of a document, and quoted in a string:
// what a language says of a whole file is said there too, of a file that is none.
#include "fresh_graph.hpp"
#include "restored.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
namespace fs = std::filesystem;

/// The samples of `language`: beside each are its goldens.
test::Project samples(const std::string& language) {
    auto files = test::read_tree(fs::path(ULSP_PLUGIN_SAMPLES) / language);
    std::erase_if(files, [](const auto& file) { return file.first.ends_with(".golden"); });
    return files;
}

std::string upper(std::string text) {
    std::ranges::transform(text, text.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return text;
}

/// `files`, and each of them again in a fence of a document and in a heredoc of a Ruby test.
test::Project shown(test::Project files, const std::string& language) {
    std::string document = "# Samples\n";
    std::string quoting = "require 'minitest'\n";
    for (const auto& [path, text] : files) {
        document.append("\n~~~~~~").append(language).append("\n").append(text).append("\n~~~~~~\n");
        const auto word = upper(language);
        quoting.append("def stub_").append(std::to_string(quoting.size())).append("\n  <<~");
        quoting.append(word).append("\n").append(text).append("\n  ").append(word).append(
            "\nend\n");
    }
    files["docs/samples.md"] = document;
    files["spec/samples_spec.rb"] = quoting;
    return files;
}

std::vector<std::string> languages() {
    std::vector<std::string> out;
    for (const auto& language : parse::LanguageRegistry::builtin().languages()) {
        out.emplace_back(language->id());
    }
    return out;
}

class Saves : public testing::Test {
protected:
    /// Starts from what was saved of the graph, makes `files_` of it by `change`, and holds it to
    /// a graph made from nothing.
    template <class Change>
    void then(const std::string& what, Change&& change) {
        graph_ = test::restored(*graph_, before_, extracted_);
        std::set<std::string> unlabelled;
        for (const auto& [path, unused] : before_) {
            unlabelled.insert(path);
        }
        change(*graph_);
        for (const auto file : graph_->settle()) {
            unlabelled.erase(std::string(graph_->resolver().path(file)));
        }
        ASSERT_EQ(test::differs(*graph_, files_, unlabelled, extracted_), "") << what;
        before_ = files_;
    }

    void put(graph::CodeGraph& g, const std::string& path, const std::string& text) {
        files_[path] = text;
        test::feed(g, path, text, extracted_);
    }

    test::Project files_;
    test::Project before_;
    test::ExtractedFiles extracted_;
    std::unique_ptr<graph::CodeGraph> graph_ =
        std::make_unique<graph::CodeGraph>(parse::LanguageRegistry::builtin());
};

class PluginSaves : public Saves, public testing::WithParamInterface<std::string> {};

TEST_P(PluginSaves, EachSampleCutAndGoneAndBack) {
    const auto own = samples(GetParam());
    ASSERT_FALSE(own.empty()) << "add a sample to tests/plugins/" << GetParam();
    files_ = shown(own, GetParam());
    before_ = files_;
    test::load(*graph_, files_, extracted_);
    const auto whole = files_;
    for (const auto& file : whole) {
        const auto& path = file.first;
        const auto& text = file.second;
        if (!graph_->resolver().find(path)) {
            continue; // a build file
        }
        const auto half = text.substr(0, text.find('\n', text.size() / 2) + 1);
        then(path + " cut", [&](auto& g) { put(g, path, half); });
        then(path + " whole again", [&](auto& g) { put(g, path, text); });
        then(path + " gone", [&](auto& g) {
            files_.erase(path);
            g.remove(path);
        });
        then(path + " back", [&](auto& g) { put(g, path, text); });
        if (HasFatalFailure()) {
            return;
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Languages, PluginSaves, testing::ValuesIn(languages()),
                         [](const auto& run) { return run.param; });

// Each other's too: a pull changes files of all of them at once, and a name of one is another's.
TEST_F(Saves, AllLanguagesAtOnce) {
    for (const auto& language : languages()) {
        for (const auto& [path, text] : samples(language)) {
            files_[language + "/" + path] = text;
        }
    }
    before_ = files_;
    test::load(*graph_, files_, extracted_);
    const auto whole = files_;
    then("every file cut", [&](auto& g) {
        for (const auto& [path, text] : whole) {
            if (g.resolver().find(path)) {
                put(g, path, text.substr(0, text.find('\n', text.size() / 2) + 1));
            }
        }
    });
    then("every second one whole again", [&](auto& g) {
        bool second = false;
        for (const auto& [path, text] : whole) {
            second = !second;
            if (second && g.resolver().find(path)) {
                put(g, path, text);
            }
        }
    });
    then("the others", [&](auto& g) {
        for (const auto& [path, text] : whole) {
            if (files_.at(path) != text) {
                put(g, path, text);
            }
        }
    });
}

} // namespace
