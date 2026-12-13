// What the indexer keeps per file. `Extracted` is a pure function of (bytes,
// language): shared by every file with that content, keyed by FactsKey, and
// what the engine cache persists so a warm start never re-parses. `FileRecord`
// is one live file of one workspace: its extraction plus the graph nodes that
// stand for it. Both are immutable once published; a change replaces them.
#ifndef ULSP_ENGINE_INDEX_FILE_RECORD_HPP
#define ULSP_ENGINE_INDEX_FILE_RECORD_HPP

#include "analysis/extract/facts_cache.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/facts_source.hpp"
#include "engine/core/hash.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// What SymbolTable::add_file derives from a definition's text.
struct DefDigest {
    std::string doc_head;
    std::uint64_t body = 0;
    std::uint64_t signature = 0;

    friend bool operator==(const DefDigest&, const DefDigest&) = default;
};

/// What a file's facts say about it without decoding them: what a warm start,
/// a status line or a stale-language check reads for every file.
struct FactsSummary {
    std::string language;
    std::uint32_t defs = 0;
    bool unparsed = false;
    bool syntax_errors = false;

    friend bool operator==(const FactsSummary&, const FactsSummary&) = default;
};

/// One file's extraction. Built from a parse, it holds its facts; read from
/// the cache, it holds the encoded bytes in the mapped segment and decodes
/// them on first use (`facts()`, `digests()`), so a warm start that answers
/// a search pays for no file's references (docs/engine/cache.md). The
/// resolver reads it as a FactsSource: a lazy entry decodes only its surface
/// to stay resident, and its references for one resolution at a time.
class Extracted final : public analysis::resolve::FactsSource {
public:
    struct Body {
        analysis::extract::FileFacts facts;
        /// One per definition, in defs order.
        std::vector<DefDigest> digests;
    };

    /// Decodes an encoded body; throws what the codec throws.
    using Decoder = Body (*)(std::string_view encoded);
    /// Decodes an encoded body's FactsSource surface alone.
    using SurfaceDecoder =
        std::unique_ptr<const analysis::extract::FileFacts> (*)(std::string_view encoded);

    Extracted(analysis::extract::FactsKey key, analysis::extract::FileFacts facts,
              std::vector<DefDigest> digests, std::string failure = {});

    /// Lazy: `encoded` stays valid while `keep` lives.
    Extracted(analysis::extract::FactsKey key, FactsSummary summary, std::string failure,
              std::string_view encoded, std::shared_ptr<const void> keep, Decoder decode,
              SurfaceDecoder decode_surface);

    ~Extracted() override = default;
    Extracted(const Extracted&) = delete;
    Extracted& operator=(const Extracted&) = delete;
    Extracted(Extracted&&) = delete;
    Extracted& operator=(Extracted&&) = delete;

    analysis::extract::FactsKey key;
    /// Why extracting this file failed: the job caught the error, so the file
    /// is a file node with no definitions and the rest of the index goes on.
    /// Empty when extraction succeeded.
    std::string failure;

    const FactsSummary& summary() const noexcept { return summary_; }

    /// Decodes on first use (thread-safe), and keeps them.
    const analysis::extract::FileFacts& facts() const { return body().facts; }

    const std::vector<DefDigest>& digests() const { return body().digests; }

    /// The encoded body a lazy entry was read from (empty when parsed): a
    /// checkpoint copies it instead of decoding and re-encoding.
    std::string_view encoded_body() const noexcept { return encoded_; }

    /// The facts are in the heap: parsed, or decoded since.
    bool decoded() const noexcept { return decoded_.load(std::memory_order_acquire); }

    /// FactsSource: the decoded facts when they are in the heap, else the
    /// surface alone, decoded once (thread-safe).
    const analysis::extract::FileFacts& surface() const override;

    /// FactsSource: the decoded facts when they are in the heap, else a
    /// decode the caller alone owns — never kept, so resolving a file does
    /// not leave its references resident.
    std::shared_ptr<const analysis::extract::FileFacts> full() const override;

private:
    const Body& body() const;
    /// Throws InvariantError when `facts` disagree with the entry's summary.
    void check_summary(const analysis::extract::FileFacts& facts) const;

    FactsSummary summary_;
    std::string_view encoded_;
    std::shared_ptr<const void> keep_;
    Decoder decode_ = nullptr;
    SurfaceDecoder decode_surface_ = nullptr;
    // Behind pointers: an entry that stays encoded costs a few words, not
    // two empty FileFacts (~1 KB) per file.
    mutable std::once_flag once_;
    mutable std::shared_ptr<const Body> body_;
    mutable std::atomic<bool> decoded_{false};
    mutable std::once_flag surface_once_;
    /// body_'s facts, or surface_body_.
    mutable const analysis::extract::FileFacts* surface_ = nullptr;
    mutable std::unique_ptr<const analysis::extract::FileFacts> surface_body_;
};

/// The summary `facts` imply.
FactsSummary summarize(const analysis::extract::FileFacts& facts);

/// A keyword label bound to the parameter it names (analysis::resolve::KeywordTarget).
struct KeywordTarget {
    std::uint32_t reference = 0;   // FileFacts reference row
    std::uint64_t callee_node = 0; // the declaring function's graph-lite node
    std::uint32_t parameter = 0;   // the callee file's FileFacts::params row

    friend bool operator==(const KeywordTarget&, const KeywordTarget&) = default;
};

struct FileRecord {
    std::string path;
    core::Hash128 content;
    /// Null for a resolver config file (tsconfig.json, go.mod, ...).
    std::shared_ptr<const Extracted> extracted;
    /// The config document's text; empty for a source file.
    std::string config;
    std::uint64_t file_node = 0;
    /// One per definition, in defs order.
    std::vector<std::uint64_t> def_nodes;
    std::vector<KeywordTarget> keyword_targets; // sorted by reference row

    bool is_config() const noexcept { return extracted == nullptr; }

    /// Source language, or empty for a resolver config file.
    std::string_view language() const noexcept {
        return extracted ? std::string_view(extracted->summary().language) : std::string_view();
    }
};

/// The declared package and nested name of a Java or Kotlin type, or empty.
std::string qualified_jvm_type(const analysis::extract::FileFacts& facts, std::uint32_t def);

using RecordPtr = std::shared_ptr<const FileRecord>;

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_FILE_RECORD_HPP
