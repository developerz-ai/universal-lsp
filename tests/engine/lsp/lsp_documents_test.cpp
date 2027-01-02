// The open documents of a session by themselves (lsp/documents.hpp), read from one thread while
// another one changes them.
#include "../index/index_fixture.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/lsp/uri.hpp"
#include "engine/rpc/message.hpp"
#include "lsp/documents.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>

namespace ulsp::test {
namespace {

// Between "it was lost" and "its whole text is here" there is no moment at which the file on the
// disk is the document: who read that would answer of a text that no editor shows.
TEST(LspDocuments, OneThatGetsItsTextBackIsNeverReadFromTheDisk) {
    const TempDir scratch;
    const auto path = fs::canonical(scratch.path()) / "berth.txt";
    spit(path, "on the disk\n");
    const std::string uri = lsp::path_to_uri(path);
    const auto languages = analysis::parse::borrowed(analysis::parse::LanguageRegistry::builtin());
    lsp::detail::Documents documents(
        [&](const std::optional<std::filesystem::path>&) { return languages; }, {});
    documents.open(uri, "", 1, "in the editor\n");

    std::atomic<bool> done{false};
    std::jthread editor([&] {
        for (std::int64_t version = 2; version < 4000; ++version) {
            documents.lose(uri);
            documents.open(uri, "", version, "in the editor\n");
        }
        done = true;
    });
    std::size_t read = 0;
    std::size_t refused = 0;
    std::size_t of_the_disk = 0;
    while (!done) {
        try {
            const auto view = documents.view(uri);
            ++(view->client_version() ? read : of_the_disk);
        } catch (const rpc::RpcError&) {
            ++refused;
        }
    }
    EXPECT_EQ(of_the_disk, 0U);
    EXPECT_GT(read + refused, 0U);
}

} // namespace
} // namespace ulsp::test
