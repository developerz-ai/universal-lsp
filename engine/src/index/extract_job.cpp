#include "engine/index/extract_job.hpp"

#include "analysis/extract/symbol_key.hpp"
#include "analysis/index/doc_heads.hpp"
#include "analysis/resolve/resolver.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/crash/activity.hpp"
#include "engine/index/def_shape.hpp"
#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <mutex>
#include <new>
#include <optional>
#include <stop_token>
#include <utility>

namespace ulsp::indexer {
namespace {

namespace fs = std::filesystem;
using analysis::extract::FileFacts;
using analysis::extract::SkipReason;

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

/// Holds back all but one of the files whose tree is large: a syntax tree takes a hundred times
/// the text for as long as its file is read, and with one a thread a dozen generated files would
/// take gigabytes. No lock where the job was stopped meanwhile, or the file is a common one.
std::unique_lock<std::timed_mutex> one_large_at_a_time(std::size_t bytes,
                                                       const std::stop_token& stop) {
    constexpr std::size_t large = std::size_t{1} << 20;
    constexpr std::chrono::milliseconds look_again{20};
    static std::timed_mutex reading;
    std::unique_lock lock(reading, std::defer_lock);
    while (bytes > large && !stop.stop_requested() && !lock.try_lock_for(look_again)) {
    }
    return lock;
}

/// What a definition's text hashes to: its whole range, its signature, and its shape (the
/// range without its own name).
std::vector<DefDigest> digest(const FileFacts& facts, std::string_view text) {
    const auto hash = [text](analysis::extract::Span s) {
        return core::hash64(s.empty() || s.end > text.size()
                                ? std::string_view{}
                                : text.substr(s.begin, s.end - s.begin));
    };
    std::vector<DefDigest> out;
    out.reserve(facts.defs.size());
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        out.push_back({hash(facts.defs.range[d].bytes), hash(facts.defs.signature[d]),
                       def_shape(facts, d, text)});
    }
    return out;
}

ExtractOutcome refused(const core::Error& error) {
    using Kind = ExtractOutcome::Kind;
    const auto kind = error.code() == core::ErrorCode::source_changed ? Kind::unstable
                      : error.code() == core::ErrorCode::cancelled    ? Kind::cancelled
                                                                      : Kind::vanished;
    return {kind, nullptr, false, error.problem()};
}

bool matches(const ExtractRequest& req, std::string_view bytes) {
    return !req.require_revision ||
           (bytes.size() == req.size && core::hash128(bytes) == req.content);
}

ExtractOutcome read_config(const fs::path& root, const ExtractRequest& req) {
    auto mapped = core::MappedFile::read_source_beneath(
        root, core::path_from_utf8(req.path),
        {.max_bytes = workspace::max_index_bytes, .stop = req.stop});
    if (!mapped) {
        return refused(mapped.error());
    }
    if (!matches(req, mapped.value().view())) {
        return {ExtractOutcome::Kind::unstable, nullptr, false, {}};
    }
    auto record = std::make_shared<FileRecord>();
    record->path = req.path;
    record->content = req.require_revision ? req.content : core::hash128(mapped.value().view());
    record->config = std::string(mapped.value().view());
    return {ExtractOutcome::Kind::config, std::move(record), false, {}};
}

/// What an extraction writes down beside the facts, for scans that decode none.
struct Said {
    std::string words;
    std::string prose;
};

/// Parses and extracts `bytes`, `said` with them. Throws whatever extraction throws; the caller is
/// the seam that turns it into a failed file.
core::Result<FileFacts>
parse_and_extract(const ExtractRequest& req, const analysis::parse::Language& language,
                  const analysis::parse::LanguageRegistry& registry, std::string_view bytes,
                  std::pmr::memory_resource* scratch, RecentTrees* trees, ExtractCounters& counters,
                  const ExtractFault& fault, Said& said) {
    const analysis::extract::ExtractContext context{.registry = &registry,
                                                    .stop = req.stop,
                                                    .scratch = scratch,
                                                    .skip = skip_policy_for(language),
                                                    .words = &said.words,
                                                    .prose = &said.prose};
    const auto alone = one_large_at_a_time(bytes.size(), req.stop);
    analysis::parse::TimeLimit limit(req.max_time);
    const auto extract = [&]() -> core::Result<FileFacts> {
        if (fault) {
            fault(req.path);
        }
        if (!req.edit || trees == nullptr) {
            return analysis::extract::extract_file_facts(language, bytes, context);
        }
        auto extraction = trees->extract(req.path, language, bytes, context);
        if (extraction.incremental) {
            counters.incremental.fetch_add(1, std::memory_order_relaxed);
        }
        return std::move(extraction.facts);
    };
    auto facts = [&]() -> core::Result<FileFacts> {
        try {
            return extract();
        } catch (const core::Cancelled& stopped) {
            // What throws at the limit instead of returning. Taken for a stop, the file
            // would stay pending and be tried for ever.
            return core::fail(stopped);
        }
    }();
    if (!facts && !req.stop.stop_requested() && limit.over()) {
        throw core::BudgetExceeded("indexer::extract",
                                   "parsing took over " + std::to_string(req.max_time.count()) +
                                       " ms of processor time",
                                   "exclude the file in ulsp.toml if it is generated");
    }
    if (facts) {
        // The materializer keys every definition; a fact it would refuse must
        // fail this file here, not the whole commit later.
        static_cast<void>(analysis::extract::symbol_keys(req.path, facts.value()));
    }
    return facts;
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
    const core::ArenaScope scope;
    const auto open = [&] {
        return core::MappedFile::read_source_beneath(root, core::path_from_utf8(req.path),
                                                     {.max_bytes = workspace::max_index_bytes,
                                                      .stop = req.stop,
                                                      .memory = scope.resource()});
    };
    std::optional<core::MappedFile> file; // opened early when the text names the language
    if (req.language.empty() && registry.reads_text(req.path)) {
        auto mapped = open();
        if (!mapped) { // never named from no text, then extracted from a second read
            return refused(mapped.error());
        }
        if (!matches(req, mapped.value().view())) {
            return {ExtractOutcome::Kind::unstable, nullptr, false, {}};
        }
        file = std::move(mapped).value();
    }
    const analysis::parse::Language* language = nullptr;
    const core::Hash128 read =
        file && !req.require_revision ? core::hash128(file->view()) : req.content;
    try {
        language = detect_language(registry, req.path, req.language,
                                   file ? file->view() : std::string_view{});
        language = language == nullptr ? registry.find(req.included) : language;
    } catch (const core::ConfigError& e) {
        return {ExtractOutcome::Kind::no_language, nullptr, false, e.what(), read};
    }
    if (language == nullptr) {
        return {ExtractOutcome::Kind::no_language, nullptr, false, {}, read};
    }
    const crash::Doing doing(&crash::Activity::language, language->id());
    auto record = std::make_shared<FileRecord>();
    record->path = req.path;
    record->content = read; // the bytes that named the language, should the file have moved on
    analysis::extract::FactsKey key{read, language->extractor_version()};
    if (auto hit = (req.require_revision || file) ? lookup(key) : nullptr) {
        record->extracted = std::move(hit);
        counters.reused.fetch_add(1, std::memory_order_relaxed);
        return {ExtractOutcome::Kind::source, std::move(record), true, {}};
    }

    FileFacts facts;
    std::vector<DefDigest> digests;
    Said said;
    std::string docs;
    if (req.node_only) {
        facts.language = std::string(language->id());
        facts.unparsed = true;
        facts.skip = SkipReason::minified;
    } else {
        if (!file) {
            auto mapped = open();
            if (!mapped) {
                return refused(mapped.error());
            }
            if (!matches(req, mapped.value().view())) {
                return {ExtractOutcome::Kind::unstable, nullptr, false, {}};
            }
            file = std::move(mapped).value();
        }
        const std::string_view bytes = file->view();
        if (!req.require_revision) {
            key.content = core::hash128(bytes);
            record->content = key.content;
        }
        try {
            auto parsed = parse_and_extract(req, *language, registry, bytes, scope.resource(),
                                            trees, counters, fault, said);
            if (!parsed) {
                if (parsed.error().code() == core::ErrorCode::cancelled) {
                    return {ExtractOutcome::Kind::cancelled, nullptr, false, {}};
                }
                return {ExtractOutcome::Kind::no_language, nullptr, false, parsed.error().what(),
                        key.content};
            }
            facts = std::move(parsed).value();
            if (facts.language.empty()) {
                facts.language = std::string(language->id());
            }
            digests = digest(facts, bytes);
            docs = encode_docs(analysis::index::doc_heads_of(facts, bytes));
        } catch (const core::Cancelled&) {
            return {ExtractOutcome::Kind::cancelled, nullptr, false, {}};
        } catch (const std::bad_alloc&) {
            throw; // the process is out of memory, not this file
        } catch (const core::PluginError&) {
            throw; // a language's plugin did not load: no fault of this file to record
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
    record->extracted =
        std::make_shared<Extracted>(key, std::move(facts), std::move(digests), std::string{},
                                    Extracted::Beside{said.words, docs, said.prose});
    counters.parsed.fetch_add(1, std::memory_order_relaxed);
    return {ExtractOutcome::Kind::source, std::move(record), false, {}};
}

} // namespace

const analysis::parse::Language* detect_language(const analysis::parse::LanguageRegistry& registry,
                                                 const std::string& path,
                                                 const std::string& override_id,
                                                 std::string_view text) {
    if (override_id.empty()) {
        return registry.detect(path, text);
    }
    const auto* language = registry.find_by_name(override_id);
    if (language == nullptr) {
        throw core::ConfigError("indexer::detect_language",
                                "'" + path + "' is mapped to unknown language '" + override_id +
                                    "'",
                                "fix the language override in ulsp.toml");
    }
    return language;
}

std::vector<ExtractOutcome>
run_extract_jobs(const fs::path& root, std::span<const ExtractRequest> requests,
                 const analysis::parse::LanguageRegistry& registry, const FactsLookup& lookup,
                 core::BackgroundPool& pool, ExtractCounters& counters, RecentTrees* trees,
                 const ExtractFault& fault, const ExtractProgress& progress,
                 const ExtractSink& parsed) {
    if (pool.runs_on_this_thread()) {
        throw core::InvariantError("indexer::run_extract_jobs", "called from a pool worker",
                                   "drive the index from its owner thread, never from the pool "
                                   "it fans out to (the wait would deadlock)");
    }
    std::vector<ExtractOutcome> out(requests.size());
    std::atomic<std::size_t> done{0};
    std::vector<core::TaskHandle> tasks;
    tasks.reserve(requests.size());
    for (std::size_t i = 0; i < requests.size(); ++i) {
        tasks.push_back(pool.submit(requests[i].size, [&, i](const std::stop_token&) {
            out[i] = extract_one(root, requests[i], registry, lookup, counters, trees, fault);
            if (parsed && out[i].kind == ExtractOutcome::Kind::source && !out[i].reused) {
                parsed(out[i].record->extracted, requests[i].size);
            }
            if (progress) {
                progress(++done, requests.size());
            }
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
