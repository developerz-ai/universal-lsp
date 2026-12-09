#include "engine/cache/checkpoint.hpp"

#include "engine/cache/column_codec.hpp"
#include "engine/cache/location.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/cache/view_codec.hpp"

#include <algorithm>
#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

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
    merkle_section = 7,
    resolve_section = 8,
    facts_section = 9,
    search_section = 10,
    keyword_targets_section = 12,
};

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
    ByteWriter w;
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
    std::vector<workspace::StoredFile> files(r.count(4 + sizeof(workspace::FileStat)));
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
    ByteWriter w;
    w.u32(static_cast<std::uint32_t>(records.size()));
    for (const auto& rec : records) {
        w.str(rec->path);
        w.pod(rec->content);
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
        const auto& targets = records[i]->keyword_targets;
        if (targets.empty()) {
            continue;
        }
        w.u32(i);
        w.u32(static_cast<std::uint32_t>(targets.size()));
        for (const auto& target : targets) {
            w.u32(target.reference);
            w.u64(target.parameter_node);
        }
    }
    return w.take();
}

std::string encode_merkle(const MerkleTree& tree) {
    ByteWriter w;
    w.u32(static_cast<std::uint32_t>(tree.entries().size()));
    for (const auto& e : tree.entries()) {
        w.str(e.path);
        w.pod(e.hash);
    }
    return w.take();
}

MerkleTree decode_merkle(std::string_view bytes) {
    ByteReader r(bytes, "MERKLE");
    std::vector<MerkleTree::Entry> entries(r.count(4 + sizeof(core::Hash128)));
    for (auto& e : entries) {
        e.path = std::string(r.str());
        e.hash = r.pod<core::Hash128>();
    }
    r.expect_done();
    try {
        return MerkleTree::from_entries(std::move(entries));
    } catch (const core::InvariantError& e) {
        r.fail(e.problem());
    }
}

/// An exclusive advisory lock on `dir/lock`, held for one checkpoint write.
class WriterLock {
public:
    explicit WriterLock(const fs::path& dir) {
#if !defined(_WIN32)
        const fs::path path = dir / "lock";
        fd_ = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (fd_ < 0 || ::flock(fd_, LOCK_EX) != 0) {
            throw core::IoError("cache::write_checkpoint", "cannot lock '" + path.string() + "'",
                                "check permissions of the cache directory");
        }
#else
        static_cast<void>(dir); // Windows: one writer per cache dir until the daemon (slice 16)
#endif
    }

    ~WriterLock() {
        if (fd_ >= 0) {
#if !defined(_WIN32)
            ::close(fd_); // releases the flock
#endif
        }
    }

    WriterLock(const WriterLock&) = delete;
    WriterLock& operator=(const WriterLock&) = delete;
    WriterLock(WriterLock&&) = delete;
    WriterLock& operator=(WriterLock&&) = delete;

private:
    int fd_ = -1;
};

std::uint64_t newest_sequence(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir / index_file, ec)) {
        return 0;
    }
    try {
        return read_meta(dir).sequence;
    } catch (const CacheRejected&) {
        return 0; // a corrupt checkpoint is about to be replaced: its number is moot
    }
}

void remove_stale(const fs::path& dir, const std::vector<FactsSegment>& segments,
                  const PackIndex& packs) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        // Graph files are what caches before ulix format 5 kept beside index.ulix.
        const bool stale_graph = name.starts_with("graph-");
        const bool stale_facts =
            name.starts_with("facts-") &&
            std::none_of(segments.begin(), segments.end(),
                         [&](const FactsSegment& s) { return s.file == name; });
        const bool stale_pack = name.starts_with("pack-") &&
                                std::none_of(packs.packs.begin(), packs.packs.end(),
                                             [&](const PackFile& p) { return p.file == name; });
        const bool stale_tmp = name.ends_with(".tmp");
        if (stale_graph || stale_facts || stale_pack || stale_tmp) {
            std::error_code ignored; // a concurrent snapshot may hold a link: harmless
            fs::remove(entry.path(), ignored);
        }
    }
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
    const WriterLock lock(dir);
    Written out;
    state.meta.sequence = std::max(state.meta.sequence, newest_sequence(dir) + 1);
    const auto& records = state.model->records;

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
    std::vector<MerkleLeaf> leaves;
    leaves.reserve(state.files.size());
    for (const auto& f : state.files) {
        leaves.push_back({f.path, f.hash});
    }
    ulix.add(files_section, encode_files(state.files));
    ulix.add(facts_section, encode_segments(facts.segments));
    ulix.add(records_section, encode_records(records));
    if (auto targets = encode_keyword_targets(records); !targets.empty()) {
        ulix.add(keyword_targets_section, std::move(targets));
    }
    ulix.add(merkle_section, encode_merkle(MerkleTree::build(leaves)));
    ulix.add(packs_section, encode_pack_index(out.packs));
    const std::string bytes = ulix.bytes();
    write_atomic(dir / index_file, bytes, fault);
    step("cleanup");
    remove_stale(dir, facts.segments, out.packs);
    out.sequence = state.meta.sequence;
    out.index_bytes = bytes.size();
    out.bytes = out.facts_bytes + out.pack_bytes + out.index_bytes;
    out.segments = facts.segments;
    return out;
}

CheckpointReader::CheckpointReader(const fs::path& dir)
    : dir_(dir), file_(CheckpointFile::open(dir)),
      meta_(decode_meta(file_->require(meta_section, "META"))) {
    ByteReader r(file_->require(languages_section, "LANGS"), "LANGS");
    const auto n = r.count(4 + 8);
    for (std::uint32_t i = 0; i < n; ++i) {
        std::string id(r.str());
        languages_.emplace_back(std::move(id), r.u64());
    }
    r.expect_done();
}

std::vector<workspace::StoredFile> CheckpointReader::files() const {
    return decode_files(file_->require(files_section, "FILES"));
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

LoadedCheckpoint load_checkpoint(const fs::path& dir, const indexer::FactsLookup& base) {
    return CheckpointReader(dir).load(base);
}

LoadedCheckpoint CheckpointReader::load(const indexer::FactsLookup& base) const {
    const CheckpointFile& file = *file_;
    file.verify_packs();
    LoadedCheckpoint out;
    out.state.meta = meta_;
    out.state.languages = languages_;
    out.state.files = files();
    out.state.segments = segments();
    out.state.packs = file.packs();
    out.bytes = file.size() + read_facts(dir_, out.state.segments, out.extracted);
    {
        ByteReader r(file.require(records_section, "RECORDS"), "RECORDS");
        const auto n = r.count(4 + 16 + 1 + 8 + 4);
        out.state.records.reserve(n);
        ByteReader targets(file.section(keyword_targets_section).value_or(""), "KEYWORD_TARGETS");
        auto next = targets.done() ? n : targets.u32();
        for (std::uint32_t i = 0; i < n; ++i) {
            auto rec = std::make_shared<indexer::FileRecord>();
            rec->path = std::string(r.str());
            rec->content = r.pod<core::Hash128>();
            const bool config = r.u8() != 0;
            bool found = true;
            if (config) {
                rec->config = std::string(r.str());
            } else {
                FactsKey key;
                key.content = r.pod<core::Hash128>();
                key.extractor_version = r.u64();
                if (const auto it = out.extracted.find(key); it != out.extracted.end()) {
                    rec->extracted = it->second;
                } else if (auto hit = base ? base(key) : nullptr) {
                    rec->extracted = std::move(hit);
                } else {
                    found = false;
                }
            }
            rec->file_node = r.u64();
            rec->def_nodes = columns::get_column<std::uint64_t>(r);
            if (i == next) {
                const auto count = targets.count(12);
                if (config || count == 0) {
                    targets.fail("keyword targets require a source file and at least one label");
                }
                rec->keyword_targets.reserve(count);
                for (std::uint32_t j = 0; j < count; ++j) {
                    const auto reference = targets.u32();
                    const auto node = targets.u64();
                    if (node == 0 || node >= out.state.meta.node_end ||
                        (!rec->keyword_targets.empty() &&
                         rec->keyword_targets.back().reference >= reference)) {
                        targets.fail("invalid node or unordered keyword reference");
                    }
                    rec->keyword_targets.push_back({reference, node});
                }
                next = targets.done() ? n : targets.u32();
                if (next <= i || next > n || (next == n && !targets.done())) {
                    targets.fail("invalid record ordinal");
                }
            }
            if (!found) {
                out.missing_facts.push_back(rec->path);
                continue;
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
        r.expect_done();
    }
    out.merkle = decode_merkle(file.require(merkle_section, "MERKLE"));
    if (!out.missing_facts.empty()) {
        return out; // the view's rows name records that are gone: not usable
    }
    out.state.model =
        adopt_view(file_, out.state.records, file.section(search_section).value_or(""));
    if (file.section(resolve_section)) {
        out.resolutions = [mapping = file_] {
            return decode_resolutions(*mapping->section(resolve_section));
        };
    }
    return out;
}

} // namespace ulsp::cache
