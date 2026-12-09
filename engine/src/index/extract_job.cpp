#include "engine/index/extract_job.hpp"

#include "analysis/extract/symbol_key.hpp"
#include "analysis/index/symbol_table.hpp"
#include "analysis/resolve/resolver.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <exception>
#include <fstream>
#include <new>
#include <utility>

namespace ulsp::indexer {
namespace {

namespace fs = std::filesystem;
using analysis::extract::FileFacts;
using analysis::extract::SkipReason;

constexpr std::size_t head_bytes = 256;

/// JSON past this size is data (lockfiles, schema snapshots, fixtures), not
/// code: a file node, never a symbol per key. Measured on dz's own repo:
/// 586 migration snapshots (273 MB) became millions of "symbols" and 17 GB
/// of RSS. FileFacts are a function of this: changing it needs an engine
/// version bump (which the extractor version folds in).
constexpr std::size_t max_json_bytes = std::size_t{64} << 10;

analysis::extract::SkipPolicy skip_policy_for(const analysis::parse::Language& language) {
    analysis::extract::SkipPolicy policy;
    if (language.id() == "json") {
        policy.max_bytes = max_json_bytes;
    }
    return policy;
}

std::string read_head(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    std::string head(head_bytes, '\0');
    in.read(head.data(), static_cast<std::streamsize>(head.size()));
    head.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    return head;
}

/// The digest columns add_file computes from text, read back from a one-file table.
std::vector<DefDigest> digest(const std::string& path, const FileFacts& facts,
                              std::string_view text) {
    analysis::index::SymbolTable table;
    table.add_file(path, facts, text, {});
    std::vector<DefDigest> out;
    out.reserve(table.size());
    for (analysis::index::Row r = 0; r < table.size(); ++r) {
        out.push_back({std::string(table.doc_head(r)), table.body_xxh3[r], table.sig_xxh3[r]});
    }
    return out;
}

ExtractOutcome read_config(const fs::path& root, const ExtractRequest& req) {
    auto mapped = core::MappedFile::open(root / req.path);
    if (!mapped) {
        return {ExtractOutcome::Kind::vanished, nullptr, false, mapped.error().problem()};
    }
    auto record = std::make_shared<FileRecord>();
    record->path = req.path;
    record->content = core::hash128(mapped.value().view());
    record->config = std::string(mapped.value().view());
    return {ExtractOutcome::Kind::config, std::move(record), false, {}};
}

/// Parses and extracts `bytes`. Throws whatever extraction throws; the caller
/// is the seam that turns it into a failed file.
RecentTrees::Extraction parse_and_extract(const ExtractRequest& req,
                                          const analysis::parse::Language& language,
                                          const analysis::parse::LanguageRegistry& registry,
                                          std::string_view bytes,
                                          std::pmr::memory_resource* scratch, RecentTrees* trees,
                                          ExtractCounters& counters, const ExtractFault& fault) {
    if (fault) {
        fault(req.path);
    }
    const analysis::extract::ExtractContext context{.registry = &registry,
                                                    .stop = req.stop,
                                                    .scratch = scratch,
                                                    .skip = skip_policy_for(language)};
    auto result = req.previous && trees != nullptr
                      ? trees->extract(req.path, language, bytes, context, req.previous)
                      : RecentTrees::Extraction{
                            analysis::extract::extract_file_facts(language, bytes, context)};
    if (result.incremental) {
        counters.incremental.fetch_add(1, std::memory_order_relaxed);
    }
    if (result.facts) {
        // The materializer keys every definition; a fact it would refuse must
        // fail this file here, not the whole commit later.
        static_cast<void>(analysis::extract::symbol_keys(req.path, result.facts.value()));
    }
    return result;
}

ExtractOutcome extract_one(const fs::path& root, const ExtractRequest& req,
                           const analysis::parse::LanguageRegistry& registry,
                           const FactsLookup& lookup, ExtractCounters& counters, RecentTrees* trees,
                           const ExtractFault& fault) {
    if (req.stop.stop_requested()) {
        return {ExtractOutcome::Kind::cancelled, nullptr, false, {}};
    }
    if (analysis::resolve::Resolver::is_config(req.path)) {
        return read_config(root, req);
    }
    const analysis::parse::Language* language = nullptr;
    try {
        language = detect_language(registry, root, req.path, req.language);
    } catch (const core::ConfigError& e) {
        return {ExtractOutcome::Kind::no_language, nullptr, false, e.what()};
    }
    if (language == nullptr) {
        return {ExtractOutcome::Kind::no_language, nullptr, false, {}};
    }
    auto record = std::make_shared<FileRecord>();
    record->path = req.path;
    record->content = req.content;
    analysis::extract::FactsKey key{req.content, language->extractor_version()};
    if (auto hit = lookup(key)) {
        record->extracted = std::move(hit);
        counters.reused.fetch_add(1, std::memory_order_relaxed);
        return {ExtractOutcome::Kind::source, std::move(record), true, {}};
    }

    FileFacts facts;
    std::vector<DefDigest> digests;
    bool reused = false;
    if (req.node_only) {
        facts.language = std::string(language->id());
        facts.unparsed = true;
        facts.skip =
            req.size > workspace::max_parse_bytes ? SkipReason::too_large : SkipReason::minified;
    } else {
        const core::ArenaScope scope;
        auto mapped = core::MappedFile::open(root / req.path, scope.resource());
        if (!mapped) {
            return {ExtractOutcome::Kind::vanished, nullptr, false, mapped.error().problem()};
        }
        const std::string_view bytes = mapped.value().view();
        key.content = core::hash128(bytes); // the bytes parsed, should the file have moved on
        record->content = key.content;
        try {
            auto extraction = parse_and_extract(req, *language, registry, bytes, scope.resource(),
                                                trees, counters, fault);
            auto& parsed = extraction.facts;
            reused = extraction.reused;
            if (!parsed) {
                if (parsed.error().code() == core::ErrorCode::cancelled) {
                    return {ExtractOutcome::Kind::cancelled, nullptr, false, {}};
                }
                return {ExtractOutcome::Kind::no_language, nullptr, false, parsed.error().what()};
            }
            facts = std::move(parsed).value();
            if (facts.language.empty()) {
                facts.language = std::string(language->id());
            }
            digests = digest(req.path, facts, bytes);
        } catch (const core::Cancelled&) {
            return {ExtractOutcome::Kind::cancelled, nullptr, false, {}};
        } catch (const std::bad_alloc&) {
            throw; // the process is out of memory, not this file
        } catch (const std::exception& e) {
            // The job seam: this file fails alone, a file node with no
            // definitions and the reason; logged and counted by the caller.
            FileFacts none;
            none.language = std::string(language->id());
            record->extracted = std::make_shared<Extracted>(key, std::move(none),
                                                            std::vector<DefDigest>{}, e.what());
            std::string problem = "extraction failed, indexed as a file without symbols: " +
                                  record->extracted->failure;
            counters.failed.fetch_add(1, std::memory_order_relaxed);
            return {ExtractOutcome::Kind::source, std::move(record), false, std::move(problem)};
        }
    }
    record->extracted = std::make_shared<Extracted>(key, std::move(facts), std::move(digests));
    auto& counter = reused ? counters.reused : counters.parsed;
    counter.fetch_add(1, std::memory_order_relaxed);
    return {ExtractOutcome::Kind::source, std::move(record), reused, {}};
}

} // namespace

const analysis::parse::Language* detect_language(const analysis::parse::LanguageRegistry& registry,
                                                 const fs::path& root, const std::string& path,
                                                 const std::string& override_id) {
    if (!override_id.empty()) {
        const auto* language = registry.find_by_name(override_id);
        if (language == nullptr) {
            throw core::ConfigError("indexer::detect_language",
                                    "'" + path + "' is mapped to unknown language '" + override_id +
                                        "'",
                                    "fix the language override in ulsp.toml");
        }
        return language;
    }
    if (const auto* language = registry.detect(path, {})) {
        return language;
    }
    return registry.detect(path, read_head(root / path));
}

std::vector<ExtractOutcome> run_extract_jobs(const fs::path& root,
                                             std::span<const ExtractRequest> requests,
                                             const analysis::parse::LanguageRegistry& registry,
                                             const FactsLookup& lookup, core::BackgroundPool& pool,
                                             ExtractCounters& counters, RecentTrees* trees,
                                             const ExtractFault& fault) {
    if (pool.runs_on_this_thread()) {
        throw core::InvariantError("indexer::run_extract_jobs", "called from a pool worker",
                                   "drive the index from its owner thread, never from the pool "
                                   "it fans out to (the wait would deadlock)");
    }
    std::vector<ExtractOutcome> out(requests.size());
    std::vector<core::TaskHandle> tasks;
    tasks.reserve(requests.size());
    for (std::size_t i = 0; i < requests.size(); ++i) {
        tasks.push_back(pool.submit(requests[i].size, [&, i](const std::stop_token&) {
            out[i] = extract_one(root, requests[i], registry, lookup, counters, trees, fault);
        }));
    }
    // Every task writes into `out`: wait for all before rethrowing the first failure.
    std::exception_ptr failure;
    for (const core::TaskHandle& task : tasks) {
        try {
            task.wait();
        } catch (...) {
            failure = failure ? failure : std::current_exception();
        }
    }
    if (failure) {
        std::rethrow_exception(failure);
    }
    return out;
}

} // namespace ulsp::indexer
