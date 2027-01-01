// What the indexer keeps per file. `Extracted` is a pure function of (bytes,
// language): shared by every file with that content, keyed by FactsKey, and
// what the engine cache persists so a warm start never re-parses. `FileRecord`
// is one live file of one workspace: its extraction plus the graph nodes that
// stand for it. Both are immutable once published; a change replaces them.
#ifndef ULSP_ENGINE_INDEX_FILE_RECORD_HPP
#define ULSP_ENGINE_INDEX_FILE_RECORD_HPP

#include "analysis/extract/facts_cache.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/prose.hpp"
#include "analysis/resolve/facts_source.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/once.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// The hashes of a definition's text: what two versions of it are compared by.
struct DefDigest {
    /// Of the definition with the decorators and attributes before it, wherever its grammar has
    /// them; its comments are not in it.
    std::uint64_t body = 0;
    std::uint64_t signature = 0;
    /// The body hash with the definition's own name left out (def_shape.hpp);
    /// 0 for a trivial body, which pairs no rename.
    std::uint64_t shape = 0;

    friend bool operator==(const DefDigest&, const DefDigest&) = default;
};

/// What a file's facts say about it without decoding them: what a warm start,
/// a status line or a stale-language check reads for every file.
struct FactsSummary {
    std::string language;
    std::uint32_t defs = 0;
    bool unparsed = false;
    bool syntax_errors = false;
    /// A test stands in it (FileFacts::tests): asked of every file by an answer that says there is
    /// none, which decodes no facts for it.
    bool tests = false;
    /// The same of what only its name calls one (TestKind::named).
    bool named_tests = false;
    /// What a warm start asks of every file, for no name of the file leads to it
    /// (analysis::resolve::Saved): a literal says where constants are autoloaded from, a framework
    /// hands on what a function gives, and all else that is so.
    bool sets_autoload = false;
    bool provides = false;
    bool found_by_no_name = false;
    /// analysis::resolve::package_key.
    std::uint32_t package = 0;

    friend bool operator==(const FactsSummary&, const FactsSummary&) = default;
};

/// What the lazy entries of one opened cache share. A cache passes its checksums
/// when it is opened; whether an entry decodes is known at its first use, on
/// whichever thread that is. That reader gets `CacheRejected`; the index that
/// opened the cache finds it here and rebuilds (WorkspaceIndex). Thread-safe.
class DecodeHealth {
public:
    /// The first reason is kept.
    void reject(std::string_view why) {
        const std::scoped_lock lock(mutex_);
        if (!rejected_.load(std::memory_order_relaxed)) {
            why_ = why;
            rejected_.store(true, std::memory_order_release);
        }
    }

    bool rejected() const noexcept { return rejected_.load(std::memory_order_acquire); }

    std::string why() const {
        const std::scoped_lock lock(mutex_);
        return why_;
    }

private:
    mutable std::mutex mutex_;
    std::atomic<bool> rejected_{false};
    std::string why_;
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

    /// What is kept beside the facts, and read without decoding one.
    struct Beside {
        /// The words of its code (analysis/extract/code_words.hpp); empty: nobody read them.
        std::string_view words;
        /// encode_docs(): what doc_heads() gives.
        std::string_view docs;
        /// encode_prose() (analysis/extract/prose.hpp): what prose() gives.
        std::string_view prose;
    };

    Extracted(analysis::extract::FactsKey key, analysis::extract::FileFacts facts,
              std::vector<DefDigest> digests, std::string failure = {}, Beside beside = {});

    /// Lazy: `beside` and `encoded` stay valid while `keep` lives, and so does `health`
    /// (null: nobody is told of an entry that does not decode).
    Extracted(analysis::extract::FactsKey key, FactsSummary summary, std::string failure,
              Beside beside, std::string_view encoded, std::shared_ptr<const void> keep,
              Decoder decode, SurfaceDecoder decode_surface, DecodeHealth* health = nullptr);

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

    const Beside& beside() const noexcept { return beside_; }

    /// The docs of its definitions (analysis::index::DocHeads), read anew by each call.
    std::vector<std::string> doc_heads() const;

    /// Where its comments and strings are, read anew by each call.
    analysis::extract::ProseMap prose() const;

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
    /// `decode()`; a failure is reported to `health_` and thrown as CacheRejected.
    template <class F>
    auto checked(F&& decode) const;

    FactsSummary summary_;
    Beside beside_;
    std::string_view encoded_;
    std::shared_ptr<const void> keep_; // owns what both of these view
    Decoder decode_ = nullptr;
    SurfaceDecoder decode_surface_ = nullptr;
    DecodeHealth* health_ = nullptr; // `keep_` owns it
    // Behind pointers: an entry that stays encoded costs a few words, not
    // two empty FileFacts (~1 KB) per file.
    mutable core::Once once_;
    mutable std::shared_ptr<const Body> body_;
    mutable std::atomic<bool> decoded_{false};
    mutable core::Once surface_once_;
    /// body_'s facts, or surface_body_.
    mutable const analysis::extract::FileFacts* surface_ = nullptr;
    mutable std::unique_ptr<const analysis::extract::FileFacts> surface_body_;
};

/// The docs of a file's definitions (analysis::index::doc_heads_of) as Extracted holds
/// them, small; empty for none.
std::string encode_docs(const std::vector<std::string>& heads);

/// The summary `facts` imply.
FactsSummary summarize(const analysis::extract::FileFacts& facts);

/// A keyword label bound to the parameter it names (analysis::resolve::KeywordTarget).
struct KeywordTarget {
    std::uint32_t reference = 0;   // FileFacts reference row
    std::uint64_t callee_node = 0; // the declaring function's graph-lite node
    std::uint32_t parameter = 0;   // the callee file's FileFacts::params row

    friend bool operator==(const KeywordTarget&, const KeywordTarget&) = default;
};

/// What one reference is proven to mean, of a name whose references in its scope do not all mean
/// the same (analysis::resolve::ProvenRef): a row for each definition that it may be, where it is
/// proven to be one of them.
struct ProvenRef {
    std::uint32_t reference = 0; // FileFacts reference row
    std::uint64_t node = 0;      // the definition's graph-lite node; 0: nothing is proven

    friend bool operator==(const ProvenRef&, const ProvenRef&) = default;
};

/// What only resolving a file tells of it, and no definition or edge of the graph holds. A
/// saved file whose text only moved is not resolved again: it keeps the one it had
/// (LiveIndex::apply), so whatever is added here is never lost to such a save.
struct ResolvedTables {
    std::vector<KeywordTarget> keyword_targets; // sorted by reference row
    /// By reference row: all of a name in a scope, or none. Of those with none here the edges of
    /// the scope say what they mean (reference_sites.hpp).
    std::vector<ProvenRef> proven_refs;
    /// Reference rows, ascending: whose certain edge holds as long as what is written on an object
    /// of no known class is no such object (analysis::resolve::Resolver::trusted_refs).
    std::vector<std::uint32_t> trusted_refs;

    friend bool operator==(const ResolvedTables&, const ResolvedTables&) = default;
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
    ResolvedTables resolved;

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
