#include "engine/cache/checkpoint.hpp"

#include "cache/checkpoint_dir.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/mapped_search.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/cache/view_codec.hpp"

#include <algorithm>
#include <system_error>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;
using analysis::extract::FactsKey;
using analysis::extract::FactsKeyHash;

enum Section : std::uint8_t {
    meta_section = 1,
    languages_section = 2,
    files_section = 3,
    records_section = 5,
    // 7 was MERKLE until ulix format 8: a tree derived from FILES (path,
    // hash), stored and decoded on every open, read by nothing.
    resolve_section = 8,
    facts_section = 9,
    search_section = 10,
    keyword_targets_section = 12,
    registered_calls_section = 13,
};

constexpr std::uint8_t records_format = 1;

std::string encode_meta(const CheckpointMeta& m) {
    ByteWriter w;
    w.str(m.engine_version);
    w.str(m.root);
    w.u64(m.epoch);
    w.u64(m.sequence);
    w.u64(m.node_end);
    w.u8(m.complete ? 1 : 0);
    w.str(m.base_dir);
    return w.take();
}

CheckpointMeta decode_meta(std::string_view bytes) {
    ByteReader r(bytes, "META");
    CheckpointMeta m;
    m.engine_version = std::string(r.str());
    m.root = std::string(r.str());
    m.epoch = r.u64();
    m.sequence = r.u64();
    m.node_end = r.u64();
    m.complete = r.u8() != 0;
    m.base_dir = std::string(r.str());
    r.expect_done();
    if (m.node_end == 0) {
        r.fail("node end 0: graph node ids start at 1");
    }
    return m;
}

std::string encode_files(const std::vector<workspace::StoredFile>& files) {
    std::size_t bytes = sizeof(std::uint32_t);
    for (const auto& f : files) {
        bytes += 2 * ByteWriter::longest_length + f.path.size() + f.language.size() +
                 sizeof(f.stat) + sizeof(f.hash) + sizeof(f.verified_ns) + sizeof(f.flags);
    }
    ByteWriter w;
    w.reserve(bytes);
    w.u32(static_cast<std::uint32_t>(files.size()));
    for (const auto& f : files) {
        w.str(f.path);
        w.pod(f.stat);
        w.pod(f.hash);
        w.pod(f.verified_ns);
        w.u8(f.flags);
        w.str(f.language);
    }
    return w.take();
}

std::vector<workspace::StoredFile> decode_files(std::string_view bytes) {
    ByteReader r(bytes, "FILES");
    std::vector<workspace::StoredFile> files(r.count(1 + sizeof(workspace::FileStat)));
    for (auto& f : files) {
        f.path = std::string(r.str());
        f.stat = r.pod<workspace::FileStat>();
        f.hash = r.pod<core::Hash128>();
        f.verified_ns = r.pod<std::int64_t>();
        f.flags = r.u8();
        f.language = std::string(r.str());
    }
    r.expect_done();
    return files;
}

std::string encode_records(const std::vector<indexer::RecordPtr>& records) {
    std::size_t bytes = sizeof(std::uint8_t) + sizeof(std::uint32_t);
    for (const auto& rec : records) {
        constexpr std::size_t numbers = 2 * sizeof(core::Hash128) + 2 * sizeof(std::uint64_t) + 1;
        bytes += 5 * ByteWriter::longest_length + rec->path.size() + rec->language().size() +
                 numbers + rec->config.size() + rec->def_nodes.size();
    }
    ByteWriter w;
    w.reserve(bytes); // a node's id takes more than its byte now and then
    w.u8(records_format);
    w.u32(static_cast<std::uint32_t>(records.size()));
    for (const auto& rec : records) {
        w.str(rec->path);
        w.pod(rec->content);
        w.str(rec->language());
        w.u8(rec->is_config() ? 1 : 0);
        if (rec->is_config()) {
            w.str(rec->config);
        } else {
            w.pod(rec->extracted->key.content);
            w.u64(rec->extracted->key.extractor_version);
        }
        w.u64(rec->file_node);
        columns::put_column(w, rec->def_nodes); // ascending ids: one byte each, mostly
    }
    return w.take();
}

std::string encode_keyword_targets(const std::vector<indexer::RecordPtr>& records) {
    ByteWriter w;
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        const auto& targets = records[i]->resolved.keyword_targets;
        if (targets.empty()) {
            continue;
        }
        w.u32(i);
        w.u32(static_cast<std::uint32_t>(targets.size()));
        for (const auto& target : targets) {
            w.u32(target.reference);
            w.u64(target.callee_node);
            w.u32(target.parameter);
        }
    }
    return w.take();
}

std::string encode_registered_calls(const std::vector<indexer::RecordPtr>& records) {
    ByteWriter w;
    for (std::uint32_t i = 0; i < records.size(); ++i) {
        const auto& sites = records[i]->resolved.registered_calls;
        if (sites.empty()) {
            continue;
        }
        w.u32(i);
        w.u32(static_cast<std::uint32_t>(sites.size()));
        for (const auto& site : sites) {
            w.u32(site.reference);
            w.u64(site.target_node);
            w.u8(site.certain ? 1 : 0);
        }
    }
    return w.take();
}

std::string encode_languages(const LanguageVersions& languages) {
    ByteWriter w;
    w.u32(static_cast<std::uint32_t>(languages.size()));
    for (const auto& [id, version] : languages) {
        w.str(id);
        w.u64(version);
    }
    return w.take();
}

} // namespace

Written write_checkpoint(const fs::path& dir, CheckpointState state,
                         const indexer::FactsLookup& base, const FaultHook& fault) {
    const auto step = [&](std::string_view name) {
        if (fault) {
            fault(name);
        }
    };
    if (state.model == nullptr) {
        throw core::InvariantError("cache::write_checkpoint", "no read model",
                                   "save the model the snapshot was published from");
    }
    const detail::WriterLock lock = detail::lock_writer(dir);
    Written out;
    state.meta.sequence = detail::next_sequence(dir, state.meta.sequence);
    const auto& records = state.model->records();

    const FactsWrite facts =
        write_facts(dir, state.meta.sequence, records, std::move(state.segments), base, fault);
    out.facts_bytes = facts.written;

    PackWriter packs(dir, state.meta.sequence, std::move(state.packs));
    add_view(packs, *state.model);
    if (state.keep_resolutions) {
        packs.keep(resolve_section);
    } else if (!state.resolutions.empty()) {
        packs.add(resolve_section, state.resolutions);
        state.resolutions = {};
    }
    if (state.keep_search) {
        packs.keep(search_section);
    } else if (!state.search.empty()) {
        packs.add(search_section, state.search);
        state.search = {};
    }
    out.packs = packs.finish(fault);
    out.pack_bytes = packs.written();

    UlixWriter ulix;
    ulix.add(meta_section, encode_meta(state.meta));
    ulix.add(languages_section, encode_languages(state.languages));
    // Cold blocks: FILES and RECORDS spell every path, RECORDS a content hash twice.
    ulix.add(files_section, encode_cold_block(encode_files(state.files)));
    ulix.add(facts_section, encode_segments(facts.segments));
    ulix.add(records_section, encode_cold_block(encode_records(records)));
    if (const auto targets = encode_keyword_targets(records); !targets.empty()) {
        ulix.add(keyword_targets_section, encode_cold_block(targets));
    }
    if (const auto sites = encode_registered_calls(records); !sites.empty()) {
        ulix.add(registered_calls_section, encode_cold_block(sites));
    }
    ulix.add(packs_section, encode_pack_index(out.packs));
    const std::string bytes = ulix.bytes();
    write_atomic(dir / index_file, bytes, fault);
    out.fingerprint = ulix_fingerprint(bytes);
    step("cleanup");
    detail::remove_stale(dir, facts.segments, out.packs);
    out.sequence = state.meta.sequence;
    out.index_bytes = bytes.size();
    out.bytes = out.facts_bytes + out.pack_bytes + out.index_bytes;
    out.segments = facts.segments;
    return out;
}

void discard_checkpoint(const fs::path& dir, const core::Hash128& fingerprint) {
    const detail::WriterLock lock = detail::lock_writer(dir);
    try {
        if (UlixFile::open(dir / index_file).fingerprint() != fingerprint) {
            return;
        }
    } catch (const CacheRejected&) {
        return; // gone, or damaged since: not the one meant, and nobody opens it
    }
    std::error_code ec;
    fs::remove(dir / index_file, ec);
    if (ec) {
        throw core::IoError("cache::discard_checkpoint",
                            "cannot remove '" + (dir / index_file).string() + "': " + ec.message(),
                            "check permissions of the cache directory");
    }
}

CheckpointReader::CheckpointReader(const fs::path& dir)
    : dir_(dir), file_(CheckpointFile::open(dir)),
      meta_(decode_meta(file_->require(meta_section, "META"))) {
    ByteReader r(file_->require(languages_section, "LANGS"), "LANGS");
    const auto n = r.count(1 + 8);
    for (std::uint32_t i = 0; i < n; ++i) {
        std::string id(r.str());
        languages_.emplace_back(std::move(id), r.u64());
    }
    r.expect_done();
}

std::vector<workspace::StoredFile> CheckpointReader::files() const {
    std::string scratch;
    return decode_files(decode_cold_block(file_->require(files_section, "FILES"), scratch));
}

std::vector<FactsSegment> CheckpointReader::segments() const {
    return decode_segments(file_->require(facts_section, "FACTS"));
}

namespace {

bool stores(const PackIndex& packs, std::uint32_t id) noexcept {
    return std::any_of(packs.sections.begin(), packs.sections.end(),
                       [id](const PackedSection& s) { return s.id == id; });
}

} // namespace

bool stores_resolutions(const PackIndex& packs) noexcept {
    return stores(packs, resolve_section);
}

bool stores_search(const PackIndex& packs) noexcept {
    return stores(packs, search_section);
}

MappedSearch map_search(const fs::path& dir, const core::Hash128& fingerprint) {
    try {
        auto file = CheckpointFile::open(dir);
        const auto bytes = file->section(search_section);
        if (!bytes || file->index().fingerprint() != fingerprint) {
            return {};
        }
        return {*bytes, std::move(file)};
    } catch (const CacheRejected&) {
        return {}; // replaced or swept while it was opened
    }
}

CheckpointMeta read_meta(const fs::path& dir) {
    return decode_meta(UlixFile::open(dir / index_file).require(meta_section, "META"));
}

std::vector<std::string> checkpoint_parts(const fs::path& dir) {
    const UlixFile index = UlixFile::open(dir / index_file);
    std::vector<std::string> parts;
    for (const auto& segment : decode_segments(index.require(facts_section, "FACTS"))) {
        parts.push_back(segment.file);
    }
    if (const auto packs = index.section(packs_section)) {
        for (const auto& pack : decode_pack_index(*packs).packs) {
            parts.push_back(pack.file);
        }
    }
    return parts;
}

LoadedCheckpoint load_checkpoint(const fs::path& dir, const indexer::FactsLookup& base,
                                 const std::shared_ptr<indexer::DecodeHealth>& health) {
    return CheckpointReader(dir).load(base, health);
}

LoadedCheckpoint
CheckpointReader::load(const indexer::FactsLookup& base,
                       const std::shared_ptr<indexer::DecodeHealth>& health) const {
    const CheckpointFile& file = *file_;
    file.verify_packs();
    LoadedCheckpoint out;
    out.state.meta = meta_;
    out.state.languages = languages_;
    out.state.files = files();
    out.state.segments = segments();
    out.state.packs = file.packs();
    out.bytes = file.size() + read_facts(dir_, out.state.segments, out.extracted, health);
    {
        std::string records_scratch;
        std::string targets_scratch;
        ByteReader r(decode_cold_block(file.require(records_section, "RECORDS"), records_scratch),
                     "RECORDS");
        const std::uint8_t format_version = r.u8();
        if (format_version != records_format) {
            r.fail("unknown checkpoint record format version: " + std::to_string(format_version));
        }
        const auto n = r.count(1 + 16 + 1 + 1 + 1 + 8 + 1);
        out.state.records.reserve(n);
        const auto stored_targets = file.section(keyword_targets_section);
        ByteReader targets(stored_targets ? decode_cold_block(*stored_targets, targets_scratch)
                                          : std::string_view{},
                           "KEYWORD_TARGETS");
        auto next = targets.done() ? n : targets.u32();
        std::string calls_scratch;
        const auto stored_calls = file.section(registered_calls_section);
        ByteReader calls(stored_calls ? decode_cold_block(*stored_calls, calls_scratch)
                                      : std::string_view{},
                         "REGISTERED_CALLS");
        auto next_call = calls.done() ? n : calls.u32();
        for (std::uint32_t i = 0; i < n; ++i) {
            auto rec = std::make_shared<indexer::FileRecord>();
            rec->path = std::string(r.str());
            rec->content = r.pod<core::Hash128>();
            const auto language = r.str();
            const bool config = r.u8() != 0;
            if (config) {
                rec->config = std::string(r.str());
            } else {
                FactsKey key;
                key.content = r.pod<core::Hash128>();
                key.extractor_version = r.u64();
                if (const auto it = out.extracted.find(key); it != out.extracted.end()) {
                    rec->extracted = it->second;
                } else if (base) {
                    rec->extracted = base(key);
                }
            }
            rec->file_node = r.u64();
            rec->def_nodes = columns::get_column<std::uint64_t>(r);
            if (i == next) {
                const auto count = targets.count(16);
                if (config || count == 0) {
                    targets.fail("keyword targets require a source file and at least one label");
                }
                rec->resolved.keyword_targets.reserve(count);
                for (std::uint32_t j = 0; j < count; ++j) {
                    const auto reference = targets.u32();
                    const auto node = targets.u64();
                    const auto parameter = targets.u32();
                    if (node == 0 || node >= out.state.meta.node_end ||
                        (!rec->resolved.keyword_targets.empty() &&
                         rec->resolved.keyword_targets.back().reference >= reference)) {
                        targets.fail("invalid node or unordered keyword reference");
                    }
                    rec->resolved.keyword_targets.push_back({reference, node, parameter});
                }
                next = targets.done() ? n : targets.u32();
                if (next <= i || next > n || (next == n && !targets.done())) {
                    targets.fail("invalid record ordinal");
                }
            }
            if (i == next_call) {
                const auto count = calls.count(13);
                if (config || count == 0) {
                    calls.fail("registered calls require a source file and at least one site");
                }
                auto& sites = rec->resolved.registered_calls;
                sites.reserve(count);
                for (std::uint32_t j = 0; j < count; ++j) {
                    indexer::RegisteredCallSite site{calls.u32(), calls.u64(), false};
                    const auto certainty = calls.u8();
                    if (site.reference == analysis::extract::kNone || site.target_node == 0 ||
                        site.target_node >= out.state.meta.node_end || certainty > 1 ||
                        (!sites.empty() && sites.back().order() >= site.order())) {
                        calls.fail("invalid registered call reference, target, order or certainty");
                    }
                    site.certain = certainty == 1;
                    sites.push_back(site);
                }
                next_call = calls.done() ? n : calls.u32();
                if (next_call <= i || next_call > n || (next_call == n && !calls.done())) {
                    calls.fail("invalid record ordinal");
                }
            }
            if (!config && !rec->extracted) {
                out.missing_facts.push_back(rec->path);
                continue;
            }
            if (language != rec->language()) {
                r.fail("language mismatch for record '" + rec->path + "'");
            }
            if (!config && rec->def_nodes.size() != rec->extracted->summary().defs) {
                r.fail("record '" + rec->path + "' has " + std::to_string(rec->def_nodes.size()) +
                       " nodes for " + std::to_string(rec->extracted->summary().defs) +
                       " definitions");
            }
            out.state.records.push_back(std::move(rec));
        }
        if (next != n) {
            targets.fail("invalid record ordinal");
        }
        targets.expect_done();
        if (next_call != n) {
            calls.fail("invalid record ordinal");
        }
        calls.expect_done();
        r.expect_done();
    }
    if (!out.missing_facts.empty()) {
        return out; // the view's rows name records that are gone: not usable
    }
    out.state.model =
        adopt_view(file_, out.state.records, file.section(search_section).value_or(""));
    for (const auto& record : out.state.records) {
        for (const auto& site : record->resolved.registered_calls) {
            const auto target = out.state.model->graph.dense(site.target_node);
            if (!target || out.state.model->graph.ref(*target).row == indexer::kNoIndex) {
                throw CacheRejected("cache::load_checkpoint",
                                    "REGISTERED_CALLS target is not a definition");
            }
        }
    }
    if (file.section(resolve_section)) {
        out.resolutions = [mapping = file_] {
            return std::make_shared<const StoredResolutions>(*mapping->section(resolve_section),
                                                             mapping);
        };
    }
    return out;
}

} // namespace ulsp::cache
