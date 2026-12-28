#include "engine/index/extract_job.hpp"

#include "analysis/extract/symbol_key.hpp"
#include "analysis/index/doc_heads.hpp"
#include "analysis/resolve/resolver.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/crash/activity.hpp"
#include "engine/workspace/defaults.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <exception>
#include <mutex>
#include <new>
#include <optional>
#include <stop_token>
#include <utility>

namespace ulsp::indexer {

using analysis::extract::FileFacts;

void definition_shapes(const FileFacts&, std::string_view, std::vector<DefDigest>&, std::size_t*);

using DigestWork = std::array<std::size_t, 3>;
std::vector<DefDigest> file_digests(const FileFacts&, std::string_view, DigestWork*);

namespace {

namespace fs = std::filesystem;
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

constexpr std::size_t digest_block = 64;
constexpr std::uint64_t digest_base = 0x9E3779B185EBCA87ULL;

constexpr auto digest_powers = [] {
    std::array<std::uint64_t, 32> powers{}; // spans use uint32_t byte offsets
    powers.front() = digest_base;
    for (std::size_t i = 1; i < powers.size(); ++i) {
        powers[i] = powers[i - 1] * powers[i - 1];
    }
    return powers;
}();

std::uint64_t shift_digest(std::uint64_t hash, std::uint32_t bytes) {
    while (bytes != 0) {
        hash *= digest_powers[static_cast<std::size_t>(std::countr_zero(bytes))];
        bytes &= bytes - 1;
    }
    return hash;
}

/// Long spans have the same full-range polynomial whether streamed or sliced from block
/// prefixes. The offset and the surrounding file never enter the digest. Small spans keep
/// XXH3. Bound direct long-span work before lazily building the shared, sparse prefix table.
class RangeDigests {
public:
    explicit RangeDigests(std::string_view text) : text_(text), direct_left_(text.size()) {}

    std::uint64_t hash(analysis::extract::Span span, std::size_t* work) {
        if (span.begin >= span.end || span.end > text_.size()) {
            return core::hash64({});
        }
        const auto size = span.end - span.begin;
        if (size < 2 * digest_block) {
            note(work, size);
            return core::hash64(text_.substr(span.begin, size));
        }
        std::uint64_t hash = 0;
        if (prefix_.empty() && size <= direct_left_) {
            direct_left_ -= size;
            hash = append(0, span.begin, span.end, work);
        } else {
            if (prefix_.empty()) {
                build_prefix(work);
            }
            const std::size_t first = span.begin / digest_block + (span.begin % digest_block != 0);
            const std::size_t last = span.end / digest_block;
            const auto middle = static_cast<std::uint32_t>((last - first) * digest_block);
            hash = append(0, span.begin, first * digest_block, work);
            hash = prefix_[last] + shift_digest(hash - prefix_[first], middle);
            hash = append(hash, last * digest_block, span.end, work);
        }
        // Mix the polynomial together with its length, in an explicitly fixed byte order.
        std::array<char, 12> key{};
        for (std::size_t i = 0; i < 8; ++i) {
            key[i] = std::bit_cast<char>(static_cast<unsigned char>(hash >> (8 * i)));
        }
        for (std::size_t i = 0; i < 4; ++i) {
            key[8 + i] = std::bit_cast<char>(static_cast<unsigned char>(size >> (8 * i)));
        }
        return core::hash64({key.data(), key.size()});
    }

private:
    static void note(std::size_t* work, std::size_t bytes) {
        if (work != nullptr) {
            *work += bytes;
        }
    }

    std::uint64_t append(std::uint64_t hash, std::size_t begin, std::size_t end,
                         std::size_t* work) const {
        note(work, end - begin);
        for (std::size_t i = begin; i < end; ++i) {
            hash = hash * digest_base + static_cast<unsigned char>(text_[i]) + 1U;
        }
        return hash;
    }

    void build_prefix(std::size_t* work) {
        const std::size_t blocks = text_.size() / digest_block;
        prefix_.reserve(blocks + 1);
        prefix_.push_back(0);
        for (std::size_t i = 0; i < blocks; ++i) {
            prefix_.push_back(
                append(prefix_.back(), i * digest_block, (i + 1) * digest_block, work));
        }
    }

    std::string_view text_;
    std::size_t direct_left_;
    std::vector<std::uint64_t> prefix_;
};

ExtractOutcome read_config(const fs::path& root, const ExtractRequest& req) {
    auto mapped = core::MappedFile::open_beneath(root, core::path_from_utf8(req.path));
    if (!mapped) {
        return {ExtractOutcome::Kind::vanished, nullptr, false, mapped.error().problem()};
    }
    auto record = std::make_shared<FileRecord>();
    record->path = req.path;
    record->content = core::hash128(mapped.value().view());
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
        return core::MappedFile::open_beneath(root, core::path_from_utf8(req.path),
                                              scope.resource());
    };
    std::optional<core::MappedFile> file; // opened early when the text names the language
    if (req.language.empty() && registry.reads_text(req.path)) {
        auto mapped = open();
        if (!mapped) { // never named from no text, then extracted from a second read
            return {ExtractOutcome::Kind::vanished, nullptr, false, mapped.error().problem()};
        }
        file = std::move(mapped).value();
    }
    const analysis::parse::Language* language = nullptr;
    // An early open identifies both the language and the facts from the same view.
    const core::Hash128 read = file ? core::hash128(file->view()) : req.content;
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
    if (auto hit = lookup(key)) {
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
                return {ExtractOutcome::Kind::vanished, nullptr, false, mapped.error().problem()};
            }
            file = std::move(mapped).value();
            // The inventory hash described an earlier read. Key the bytes we will parse.
            key.content = core::hash128(file->view());
            record->content = key.content;
        }
        const std::string_view bytes = file->view();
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
            digests = file_digests(facts, bytes, nullptr);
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

// The extraction path, with optional source-byte accounting for body, signature and shape.
std::vector<DefDigest> file_digests(const FileFacts& f, std::string_view text, DigestWork* work) {
    RangeDigests ranges(text);
    std::vector<DefDigest> out;
    out.reserve(f.defs.size());
    for (std::uint32_t d = 0; d < f.defs.size(); ++d) {
        out.push_back({ranges.hash(f.defs.range[d].bytes, work ? &(*work)[0] : nullptr),
                       ranges.hash(f.defs.signature[d], work ? &(*work)[1] : nullptr), 0});
    }
    definition_shapes(f, text, out, work ? &(*work)[2] : nullptr);
    return out;
}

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
