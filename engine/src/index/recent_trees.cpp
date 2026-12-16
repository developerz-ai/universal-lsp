#include "engine/index/recent_trees.hpp"

#include "analysis/extract/skip_policy.hpp"

#include <algorithm>
#include <optional>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::parse::InteractiveTree;

core::Cancelled cancelled() {
    return {"indexer::RecentTrees", "stop requested during the parse",
            "none: the file stays pending and is extracted again"};
}

} // namespace

analysis::parse::TextEdit edit_between(std::string_view old_text, std::string_view next) {
    const auto inside = [](std::string_view text, std::size_t at) {
        return at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0U) == 0x80U;
    };
    const auto [o, n] = std::ranges::mismatch(old_text, next);
    auto prefix = static_cast<std::size_t>(o - old_text.begin());
    // Both ends on character boundaries in both texts (é -> ê shares its lead
    // byte): an internal offset never lands inside a character.
    while (prefix > 0 && (inside(old_text, prefix) || inside(next, prefix))) {
        --prefix;
    }
    const std::size_t room = std::min(old_text.size(), next.size()) - prefix;
    std::size_t suffix = 0;
    while (suffix < room &&
           old_text[old_text.size() - 1 - suffix] == next[next.size() - 1 - suffix]) {
        ++suffix;
    }
    while (suffix > 0 &&
           (inside(old_text, old_text.size() - suffix) || inside(next, next.size() - suffix))) {
        --suffix;
    }
    return {static_cast<std::uint32_t>(prefix),
            static_cast<std::uint32_t>(old_text.size() - suffix),
            next.substr(prefix, next.size() - suffix - prefix)};
}

RecentTrees::RecentTrees(std::size_t capacity, std::size_t max_bytes)
    : capacity_(capacity), max_bytes_(max_bytes) {
    if (capacity_ == 0) {
        throw core::InvariantError("indexer::RecentTrees", "capacity 0",
                                   "retain at least one tree, or do not construct one");
    }
}

std::size_t RecentTrees::size() const {
    const std::scoped_lock lock(mutex_);
    return entries_.size();
}

RecentTrees::Extraction RecentTrees::extract(const std::string& path,
                                             const analysis::parse::Language& language,
                                             std::string_view bytes,
                                             const analysis::extract::ExtractContext& context) {
    std::optional<Entry> held;
    {
        const std::scoped_lock lock(mutex_);
        if (auto node = entries_.extract(path);
            !node.empty() && node.mapped().language == &language) {
            held.emplace(std::move(node.mapped()));
        }
    }
    if (analysis::extract::classify(bytes, context.skip) != analysis::extract::SkipReason::none) {
        return {analysis::extract::extract_file_facts(language, bytes, context), false};
    }
    analysis::extract::ExtractContext extraction_context = context;
    bool incremental = false;
    // Full-parse snapshot borrowed by ExtractContext::full_parse_snapshot.
    // It must outlive extract_from_tree(), which compares parent chains against
    // it; a local inside the `if` below would dangle when extraction runs.
    analysis::parse::TreeHandle snapshot;
    if (held) {
        // Only a tree from a full parse may seed the divergence snapshot.
        // An incremental tree is itself suspect: comparing against it would
        // report drift from drift. Skipping it means the next full parse
        // (every N edits, or on save) refreshes the baseline.
        const bool clean_baseline = held->tree.edits_since_full() == 0;
        if (clean_baseline) {
            snapshot = held->tree.copy_tree();
        }
        auto reparsed = held->tree.apply(edit_between(held->tree.text(), bytes), context.stop);
        if (!reparsed) {
            return {core::fail(cancelled()), false};
        }
        incremental = reparsed.value() == analysis::parse::ReparseKind::incremental;
        // With no clean full parse to compare against, skip divergence checks
        // rather than passing a stale or empty snapshot down to extraction.
        if (incremental && clean_baseline) {
            extraction_context.full_parse_snapshot = snapshot.get();
        }
    } else {
        auto opened =
            InteractiveTree::open(language.ts_language(), std::string(bytes), context.stop);
        if (!opened) {
            return {core::fail(cancelled()), false};
        }
        held.emplace(Entry{&language, std::move(opened).value(), 0});
    }
    extraction_context.reparse_kind = incremental ? analysis::parse::ReparseKind::incremental
                                                  : analysis::parse::ReparseKind::full;
    Extraction out{analysis::extract::extract_from_tree(language, held->tree.tree(), bytes,
                                                        extraction_context),
                   incremental};
    if (extraction_context.diverged) {
        held->tree.force_full_reparse();
    }
    if (bytes.size() <= max_bytes_) {
        const std::scoped_lock lock(mutex_);
        held->used = ++clock_;
        entries_.insert_or_assign(path, std::move(*held));
        while (entries_.size() > capacity_) {
            entries_.erase(std::ranges::min_element(entries_, {},
                                                    [](const auto& e) { return e.second.used; }));
        }
    }
    return out;
}

} // namespace ulsp::indexer
