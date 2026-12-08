#include "engine/lsp/document_store.hpp"

#include "engine/core/error.hpp"
#include "engine/text/line_index.hpp"

#include <utility>

namespace ulsp::lsp {
namespace {

constexpr std::string_view seam = "lsp::DocumentStore";

core::ProtocolError not_open(std::string_view uri, std::string_view method) {
    return core::ProtocolError(
        std::string(seam), std::string(method) + " for " + std::string(uri) + ", which is not open",
        "send textDocument/didOpen first");
}

core::ByteOffset to_offset(const text::LineIndex& index, text::WirePosition position,
                           text::PositionEncoding encoding) {
    core::Result<core::ByteOffset> offset = index.from_wire(position, encoding);
    if (!offset) {
        const core::Error& error = offset.error(); // a column inside a character
        throw core::ProtocolError(error.seam(), error.problem(), error.fix());
    }
    return offset.value();
}

/// One change against `text`, applied in place; returns it in byte offsets.
ByteEdit apply(std::string& text, const ContentChange& change, text::PositionEncoding encoding) {
    if (!change.range) {
        ByteEdit whole{0, static_cast<std::uint32_t>(text.size()), change.text};
        text = change.text;
        return whole;
    }
    const text::LineIndex index(text);
    const core::ByteOffset start = to_offset(index, change.range->start, encoding);
    const core::ByteOffset end = to_offset(index, change.range->end, encoding);
    if (end < start) {
        throw core::ProtocolError(
            std::string(seam),
            "change range ends (line " + std::to_string(change.range->end.line) +
                ") before it starts (line " + std::to_string(change.range->start.line) + ")",
            "send ranges with start <= end");
    }
    text.replace(start.value(), end.value() - start.value(), change.text);
    return {start.value(), end.value(), change.text};
}

} // namespace

void DocumentStore::open(std::string uri, std::string language_id, std::int64_t version,
                         std::string text) {
    const std::scoped_lock lock(mutex_);
    const auto [where, inserted] =
        documents_.try_emplace(std::move(uri), Document{std::move(language_id), version, {}});
    if (!inserted) {
        throw core::ProtocolError(std::string(seam),
                                  "didOpen for " + where->first + ", already open",
                                  "send didClose before opening a document again");
    }
    where->second.text = std::move(text);
}

std::vector<ByteEdit> DocumentStore::change(std::string_view uri, std::int64_t version,
                                            std::span<const ContentChange> changes,
                                            text::PositionEncoding encoding) {
    std::string updated;
    {
        const std::scoped_lock lock(mutex_);
        const auto found = documents_.find(uri);
        if (found == documents_.end()) {
            throw not_open(uri, "didChange");
        }
        if (version <= found->second.version) {
            throw core::ProtocolError(std::string(seam),
                                      "didChange for " + std::string(uri) + " has version " +
                                          std::to_string(version) + ", not above " +
                                          std::to_string(found->second.version),
                                      "increase the document version with every change");
        }
        updated = found->second.text;
    }
    // Only this document's worker writes it, so the copy cannot go stale while
    // the lock is released for the splices.
    std::vector<ByteEdit> applied;
    applied.reserve(changes.size());
    for (const ContentChange& change : changes) {
        applied.push_back(apply(updated, change, encoding));
    }
    const std::scoped_lock lock(mutex_);
    const auto found = documents_.find(uri);
    if (found == documents_.end()) {
        throw core::InvariantError(std::string(seam), std::string(uri) + " closed mid-change",
                                   "route a document's notifications to one lane (the URI)");
    }
    found->second.text = std::move(updated);
    found->second.version = version;
    return applied;
}

void DocumentStore::close(std::string_view uri) {
    const std::scoped_lock lock(mutex_);
    const auto found = documents_.find(uri);
    if (found == documents_.end()) {
        throw not_open(uri, "didClose");
    }
    documents_.erase(found);
}

std::optional<std::string> DocumentStore::text(std::string_view uri) const {
    const std::scoped_lock lock(mutex_);
    const auto found = documents_.find(uri);
    return found == documents_.end() ? std::nullopt : std::optional{found->second.text};
}

std::optional<std::int64_t> DocumentStore::version(std::string_view uri) const {
    const std::scoped_lock lock(mutex_);
    const auto found = documents_.find(uri);
    return found == documents_.end() ? std::nullopt : std::optional{found->second.version};
}

} // namespace ulsp::lsp
