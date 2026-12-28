// The reading of a project's files alone, one after another on one thread, and what came of
// each: a line for each file, with a hash of all that is kept of it. Two builds that write
// the same lines find the same facts, which is what a change of how they are found has to
// show; and cachegrind over one is what the change is worth. Not a ctest: it reads whatever
// checkout it is given.
//
//   engine_extract_bench <root> [<ending>...] > facts.txt
//   valgrind --tool=cachegrind --cache-sim=no engine_extract_bench <root> .ts .tsx
#include "analysis/parse/language_registry.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/facts_codec.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::indexer::ExtractOutcome;
using ulsp::indexer::ExtractRequest;

/// The files below `root` an index would read, sorted; with `endings`, those with one of them.
std::vector<ExtractRequest> files_of(const fs::path& root, std::span<char* const> endings) {
    std::vector<ExtractRequest> out;
    for (auto at = fs::recursive_directory_iterator(root); at != fs::end(at); ++at) {
        if (at->is_directory() && at->path().filename() == ".git") {
            at.disable_recursion_pending();
        }
        if (!at->is_regular_file() || at->is_symlink() ||
            at->file_size() > ulsp::workspace::max_index_bytes) {
            continue;
        }
        const std::string path = ulsp::core::path_to_utf8(at->path().lexically_relative(root));
        if (!endings.empty() &&
            std::ranges::none_of(endings, [&](std::string_view e) { return path.ends_with(e); })) {
            continue;
        }
        const auto file = ulsp::core::MappedFile::open(at->path());
        if (!file || ulsp::workspace::looks_binary(file.value().view())) {
            continue;
        }
        const std::string_view text = file.value().view();
        ExtractRequest& request = out.emplace_back();
        request.path = path;
        request.content = ulsp::core::hash128(text);
        request.size = text.size();
        request.node_only = ulsp::workspace::looks_minified(text);
        // Under valgrind a file takes fifty times as long, and one cut short has no facts.
        request.max_time = std::chrono::hours(1);
    }
    std::ranges::sort(out, {}, &ExtractRequest::path);
    return out;
}

} // namespace

int main(int argc, char** argv) {
    const std::span<char* const> args(argv, static_cast<std::size_t>(argc));
    if (args.size() < 2) {
        std::cerr << "usage: engine_extract_bench <root> [<ending>...]\n";
        return 2;
    }
    const fs::path root = args[1];
    const auto files = files_of(root, args.subspan(2));
    const auto& languages = ulsp::analysis::parse::LanguageRegistry::builtin();
    ulsp::core::BackgroundPool one_thread(1);
    ulsp::indexer::ExtractCounters counters;
    // One at a time: the facts of a file are gone before the next is read, and the lines are
    // in order.
    for (const auto& file : files) {
        const auto outcomes = ulsp::indexer::run_extract_jobs(
            root, {&file, 1}, languages, [](const auto&) { return nullptr; }, one_thread, counters,
            nullptr);
        const ExtractOutcome& outcome = outcomes.front();
        if (outcome.kind != ExtractOutcome::Kind::source) {
            continue;
        }
        const auto& extracted = *outcome.record->extracted;
        ulsp::cache::ByteWriter bytes;
        ulsp::cache::encode_extracted(bytes, extracted);
        const std::string entry = bytes.take();
        // Behind its key, whose version a changed plugin or engine changes and the facts do not.
        const auto encoded = std::string_view(entry).substr(
            sizeof(ulsp::core::Hash128) + sizeof(extracted.key.extractor_version));
        const auto hash = ulsp::core::hash128(encoded);
        std::printf("%016llx%016llx %zu %s %s%s%s\n", static_cast<unsigned long long>(hash.high),
                    static_cast<unsigned long long>(hash.low), encoded.size(),
                    extracted.summary().language.c_str(), file.path.c_str(),
                    extracted.failure.empty() ? "" : " failed: ", extracted.failure.c_str());
    }
    return 0;
}
