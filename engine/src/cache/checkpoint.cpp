#include "engine/cache/checkpoint.hpp"

#include "engine/cache/facts_codec.hpp"
#include "engine/cache/location.hpp"

#include <algorithm>
#include <system_error>
#include <unordered_set>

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
    extracted_section = 4,
    records_section = 5,
    rank_section = 6,
    merkle_section = 7,
};

std::string encode_meta(const CheckpointMeta& m) {
    ByteWriter w;
    w.str(m.engine_version);
    w.str(m.root);
    w.u64(m.epoch);
    w.u64(m.sequence);
    w.str(m.graph_file);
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
    m.graph_file = std::string(r.str());
    m.complete = r.u8() != 0;
    m.base_dir = std::string(r.str());
    r.expect_done();
    if (m.graph_file.empty() || m.graph_file.find('/') != std::string::npos) {
        r.fail("graph file name '" + m.graph_file + "' is not a plain file name");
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
        w.pods(rec->def_nodes);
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

void remove_stale(const fs::path& dir, const std::string& keep) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        const bool stale_graph = name.starts_with("graph-") && name != keep;
        const bool stale_tmp = name.ends_with(".tmp");
        if (stale_graph || stale_tmp) {
            std::error_code ignored; // a concurrent snapshot may hold a link: harmless
            fs::remove(entry.path(), ignored);
        }
    }
}

} // namespace

Written write_checkpoint(const fs::path& dir, CheckpointState state, const graph_lite_graph* graph,
                         const indexer::FactsLookup& base, const FaultHook& fault) {
    const auto step = [&](std::string_view name) {
        if (fault) {
            fault(name);
        }
    };
    const WriterLock lock(dir);
    state.meta.sequence = std::max(state.meta.sequence, newest_sequence(dir) + 1);
    state.meta.graph_file = "graph-" + std::to_string(state.meta.sequence) + ".bin";
    const fs::path graph_path = dir / state.meta.graph_file;
    step("graph");
    std::uint64_t graph_bytes = 0;
    const auto saved = graph_lite_save(graph, graph_path.string().c_str(), &graph_bytes);
    if (saved != GRAPH_LITE_OK) {
        throw core::IoError("cache::write_checkpoint",
                            "graph_lite_save('" + graph_path.string() +
                                "') failed: " + graph_lite_status_string(saved),
                            "check free space and permissions of the cache directory");
    }

    UlixWriter ulix;
    ulix.add(meta_section, encode_meta(state.meta));
    {
        ByteWriter w;
        w.u32(static_cast<std::uint32_t>(state.languages.size()));
        for (const auto& [id, version] : state.languages) {
            w.str(id);
            w.u64(version);
        }
        ulix.add(languages_section, w.take());
    }
    std::vector<MerkleLeaf> leaves;
    leaves.reserve(state.files.size());
    for (const auto& f : state.files) {
        leaves.push_back({f.path, f.hash});
    }
    ulix.add(files_section, encode_files(state.files));
    {
        ByteWriter w;
        std::unordered_set<FactsKey, FactsKeyHash> written;
        std::vector<const indexer::Extracted*> unique;
        for (const auto& rec : state.records) {
            if (rec->is_config() || (base && base(rec->extracted->key) != nullptr) ||
                !written.insert(rec->extracted->key).second) {
                continue;
            }
            unique.push_back(rec->extracted.get());
        }
        w.u32(static_cast<std::uint32_t>(unique.size()));
        for (const auto* ex : unique) {
            encode_extracted(w, *ex);
        }
        ulix.add(extracted_section, w.take());
    }
    ulix.add(records_section, encode_records(state.records));
    {
        ByteWriter w;
        std::vector<std::uint64_t> ids;
        std::vector<float> scores;
        for (const auto& [id, score] : state.pagerank) {
            ids.push_back(id);
            scores.push_back(score);
        }
        w.pods(ids);
        w.pods(scores);
        ulix.add(rank_section, w.take());
    }
    ulix.add(merkle_section, encode_merkle(MerkleTree::build(leaves)));
    const std::string bytes = ulix.bytes();
    write_atomic(dir / index_file, bytes, fault);
    step("cleanup");
    remove_stale(dir, state.meta.graph_file);
    return {state.meta.sequence, bytes.size() + graph_bytes};
}

CheckpointReader::CheckpointReader(const fs::path& dir)
    : dir_(dir), file_(UlixFile::open(dir / index_file)),
      meta_(decode_meta(file_.require(meta_section, "META"))) {
    ByteReader r(file_.require(languages_section, "LANGS"), "LANGS");
    const auto n = r.count(4 + 8);
    for (std::uint32_t i = 0; i < n; ++i) {
        std::string id(r.str());
        languages_.emplace_back(std::move(id), r.u64());
    }
    r.expect_done();
}

std::vector<workspace::StoredFile> CheckpointReader::files() const {
    return decode_files(file_.require(files_section, "FILES"));
}

CheckpointMeta read_meta(const fs::path& dir) {
    return CheckpointReader(dir).meta();
}

LoadedCheckpoint load_checkpoint(const fs::path& dir, const indexer::FactsLookup& base) {
    return CheckpointReader(dir).load(base);
}

LoadedCheckpoint CheckpointReader::load(const indexer::FactsLookup& base) const {
    const UlixFile& file = file_;
    const fs::path& dir = dir_;
    LoadedCheckpoint out;
    out.state.meta = meta_;
    out.state.languages = languages_;
    out.state.files = files();
    {
        ByteReader r(file.require(extracted_section, "EXTRACTED"), "EXTRACTED");
        const auto n = r.count(16 + 8);
        out.extracted.reserve(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            auto ex = decode_extracted(r);
            const FactsKey key = ex->key;
            out.extracted.emplace(key, std::move(ex));
        }
        r.expect_done();
    }
    {
        ByteReader r(file.require(records_section, "RECORDS"), "RECORDS");
        const auto n = r.count(4 + 16 + 1 + 8 + 4);
        out.state.records.reserve(n);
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
            rec->def_nodes = r.pods<std::uint64_t>();
            if (!found) {
                out.missing_facts.push_back(rec->path);
                continue;
            }
            if (!config && rec->def_nodes.size() != rec->extracted->facts.defs.size()) {
                r.fail("record '" + rec->path + "' has " + std::to_string(rec->def_nodes.size()) +
                       " nodes for " + std::to_string(rec->extracted->facts.defs.size()) +
                       " definitions");
            }
            out.state.records.push_back(std::move(rec));
        }
        r.expect_done();
    }
    {
        ByteReader r(file.require(rank_section, "RANK"), "RANK");
        const auto ids = r.pods<std::uint64_t>();
        const auto scores = r.pods<float>();
        r.expect_done();
        if (ids.size() != scores.size()) {
            r.fail("pagerank ids and scores differ in length");
        }
        for (std::size_t i = 0; i < ids.size(); ++i) {
            out.state.pagerank.emplace(ids[i], scores[i]);
        }
    }
    out.merkle = decode_merkle(file.require(merkle_section, "MERKLE"));

    const fs::path graph_path = dir / out.state.meta.graph_file;
    graph_lite_graph* g = nullptr;
    std::uint64_t graph_bytes = 0;
    const auto loaded = graph_lite_load(graph_path.string().c_str(), &g, &graph_bytes);
    if (loaded != GRAPH_LITE_OK) {
        throw CacheRejected("cache::load_checkpoint", "graph '" + graph_path.string() +
                                                          "': " + graph_lite_status_string(loaded) +
                                                          " at byte " +
                                                          std::to_string(graph_bytes));
    }
    out.graph.reset(g);
    out.bytes = file.size() + graph_bytes;
    return out;
}

} // namespace ulsp::cache
