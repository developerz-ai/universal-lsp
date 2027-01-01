// What an editor's rename asks of each definition that goes with a method, and of each file for
// each name that a function is imported by: thousands of either, and no more for one than where it
// is alone. Counted in steps (steps.hpp).
#include "../lsp/lsp_fixture.hpp"
#include "lsp/rename_callers.hpp"
#include "lsp/rename_refusals.hpp"
#include "lsp/service.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

using lsp::detail::Edit;
using lsp::detail::EditedPlaces;

TEST(EngineRenameSteps, WhichDefinitionsTheEditsWrite) {
    const auto cost = [](int n) {
        std::vector<Edit> edits; // every other one in the same document
        for (int i = 0; i < n; ++i) {
            const auto begin = static_cast<std::uint32_t>(i) * 10;
            Edit& edit = edits.emplace_back();
            edit.text.uri = "file:///w/" + std::to_string(i % 2 == 0 ? 0 : i) + ".ts";
            edit.span = {begin, begin + 4};
        }
        std::size_t written = 0;
        std::size_t left = 0;
        const auto taken = steps_of([&] {
            const EditedPlaces places(edits);
            for (const Edit& edit : edits) {
                written += places.any_in(edit.text.uri, edit.span) ? 1U : 0U;
                left += places.any_in(edit.text.uri, {edit.span.end, edit.span.end + 4}) ? 0U : 1U;
            }
        });
        EXPECT_EQ(written, edits.size());
        EXPECT_EQ(left, edits.size());
        return taken;
    };
    EXPECT_LE(growth(cost, 1000), linear);
}

/// Each size is a folder of its own: a scan is of all the files of one.
class LspRenameSteps : public LspFixture {
protected:
    LspRenameSteps() {
        fs::remove_all(repo());
        fs::create_directories(repo());
    }

    static std::string directory(int n) { return "of" + std::to_string(n); }

    /// Indexes the folders, and has a service that the test asks by itself.
    void begin(const std::vector<int>& sizes) {
        std::vector<std::string> folders;
        for (const int n : sizes) {
            folders.push_back(lsp::path_to_uri(fs::canonical(repo() / directory(n))));
        }
        start(R"(["utf-16"])", folders);
        settle_index();
        lsp::IndexBackendOptions options;
        options.clock = &clock_;
        options.workspaces = &*session_;
        service_.emplace(std::move(options));
        for (const auto& folder : folders) {
            service_->folders().add({folder, "w"});
        }
    }

    lsp::detail::Context context(int n) {
        const auto hit = service_->folders().locate(fs::canonical(repo() / directory(n) / "m0.py"));
        EXPECT_TRUE(hit) << directory(n);
        return hit ? lsp::detail::Context{hit->folder, hit->relative, hit->folder->snapshot({}),
                                          std::nullopt}
                   : lsp::detail::Context{};
    }

    std::optional<lsp::detail::Service> service_;
};

// `from m1 import dock1 as dock2`, in one file after the other: each name was looked for in every
// file.
TEST_F(LspRenameSteps, TheNamesThatOneFileAfterAnotherGivesAFunction) {
    constexpr int few = 100;
    for (const int n : {few, 8 * few}) {
        spit(repo() / directory(n) / "m0.py", "def dock0(size):\n    return size\n");
        for (int i = 1; i <= n; ++i) {
            const auto before = std::to_string(i - 1);
            const auto now = std::to_string(i);
            spit(repo() / directory(n) / ("m" + now + ".py"),
                 "from m" + before + " import dock" + before + " as dock" + now + "\n");
        }
    }
    begin({few, 8 * few});
    const auto cost = [&](int n) {
        const auto ctx = context(n);
        lsp::detail::Function function;
        function.called = {"dock0"};
        const auto names = [&] {
            return lsp::detail::names_anywhere(*service_, ctx, "python", function, {});
        };
        (void)names(); // what is decoded once is no part of it
        std::size_t found = 0;
        const auto taken = steps_of([&] { found = names().size(); });
        EXPECT_EQ(found, static_cast<std::size_t>(n) + 1);
        return taken;
    };
    EXPECT_LE(growth(cost, few), linear);
}

} // namespace
} // namespace ulsp::test
