#include "engine/cache/pack_store.hpp"

#include "engine/cache/byte_codec.hpp"
#include "engine/cache/location.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace ulsp::cache {
namespace {

namespace fs = std::filesystem;

constexpr std::array<char, 8> pack_magic{'U', 'L', 'P', 'K', '\0', '\r', '\n', '\x1a'};
constexpr std::size_t pack_header = 16;
constexpr std::array<char, 8> zeros{};

/// Before the first look at bytes of a mapped pack: a page the disk has lost is a signal.
void ask_for(const core::MappedFile& file, const std::string& name, std::uint64_t offset,
             std::uint64_t length) {
    if (!file.readable(static_cast<std::size_t>(offset), static_cast<std::size_t>(length))) {
        throw CacheRejected("cache::PackStore",
                            "pack '" + name + "': the " + std::to_string(length) + " bytes from " +
                                std::to_string(offset) + " on cannot be read back from the disk");
    }
}

/// Where a chunk is: its pack, offset and length. An empty one begins where the next does, so
/// without the length the two are one.
using Place = std::tuple<std::uint32_t, std::uint64_t, std::uint64_t>;

bool plain_pack_name(std::string_view name) {
    return name.starts_with("pack-") && name.ends_with(".ulp") &&
           name.find('/') == std::string_view::npos && name.find('\\') == std::string_view::npos;
}

std::string header_bytes() {
    std::string h(pack_header, '\0');
    std::memcpy(h.data(), pack_magic.data(), pack_magic.size());
    const std::uint32_t format = ulix_format;
    std::memcpy(h.data() + pack_magic.size(), &format, sizeof(format));
    return h;
}

} // namespace

void forget_lost(const fs::path& dir, PackIndex& index) {
    std::vector<bool> there;
    there.reserve(index.packs.size());
    for (const auto& pack : index.packs) {
        there.push_back(core::still_is(dir / pack.file, pack.identity));
    }
    std::erase_if(index.sections, [&](const PackedSection& s) {
        return std::ranges::any_of(s.chunks, [&](const ChunkRef& c) { return !there[c.pack]; });
    });
}

std::string encode_pack_index(const PackIndex& index) {
    ByteWriter w;
    w.u32(static_cast<std::uint32_t>(index.packs.size()));
    for (const auto& p : index.packs) {
        w.str(p.file);
        w.u64(p.bytes);
    }
    w.u32(static_cast<std::uint32_t>(index.sections.size()));
    for (const auto& s : index.sections) {
        w.u32(s.id);
        w.u32(static_cast<std::uint32_t>(s.chunks.size()));
        for (const auto& c : s.chunks) {
            w.u32(c.pack);
            w.u64(c.offset);
            w.u64(c.length);
            w.pod(c.hash);
        }
    }
    return w.take();
}

PackIndex decode_pack_index(std::string_view bytes) {
    ByteReader r(bytes, "PACKS");
    PackIndex out;
    out.packs.resize(r.count(1 + 8));
    for (auto& p : out.packs) {
        p.file = std::string(r.str());
        p.bytes = r.u64();
        if (!plain_pack_name(p.file)) {
            r.fail("pack name '" + p.file + "' is not plain");
        }
    }
    out.sections.resize(r.count(4 + 4));
    for (auto& s : out.sections) {
        s.id = r.u32();
        s.chunks.resize(r.count(4 + 8 + 8 + sizeof(core::Hash128)));
        for (auto& c : s.chunks) {
            c.pack = r.u32();
            c.offset = r.u64();
            c.length = r.u64();
            c.hash = r.pod<core::Hash128>();
            if (c.pack >= out.packs.size() || c.offset < pack_header ||
                c.offset > out.packs[c.pack].bytes ||
                c.length > out.packs[c.pack].bytes - c.offset) {
                r.fail("section " + std::to_string(s.id) + " names a chunk outside its pack");
            }
        }
    }
    r.expect_done();
    return out;
}

PackWriter::PackWriter(fs::path dir, std::uint64_t sequence, PackIndex previous)
    : dir_(std::move(dir)), previous_(std::move(previous)) {
    fresh_.file = "pack-" + std::to_string(sequence) + ".ulp";
    // Chunks of packs a concurrent writer's cleanup removed or replaced are not reusable.
    std::vector<bool> there;
    there.reserve(previous_.packs.size());
    for (const auto& pack : previous_.packs) {
        there.push_back(pack.file != fresh_.file &&
                        core::still_is(dir_ / pack.file, pack.identity));
    }
    for (const auto& s : previous_.sections) {
        for (const auto& c : s.chunks) {
            if (there[c.pack]) {
                known_.try_emplace(Key{c.hash, c.length}, c);
            }
        }
    }
}

ChunkRef PackWriter::append(std::string_view bytes, const core::Hash128& hash) {
    if (!out_) {
        out_ = std::make_unique<AtomicWriter>(dir_ / fresh_.file);
        out_->write(header_bytes());
    }
    const auto pad = (8 - out_->size() % 8) % 8;
    out_->write(std::string_view(zeros.data(), pad));
    ChunkRef ref{static_cast<std::uint32_t>(previous_.packs.size()), out_->size(), bytes.size(),
                 hash};
    out_->write(bytes);
    return ref;
}

ChunkRef PackWriter::put(std::string_view bytes) {
    const Key key{core::hash128(bytes), bytes.size()};
    if (const auto it = known_.find(key); it != known_.end()) {
        return it->second;
    }
    const ChunkRef ref = append(bytes, key.hash);
    known_.emplace(key, ref);
    return ref;
}

void PackWriter::add(std::uint32_t id, std::string_view bytes) {
    add_chunks(id, std::span<const std::string_view>(&bytes, 1));
}

void PackWriter::add_chunks(std::uint32_t id, std::span<const std::string_view> chunks) {
    if (std::any_of(sections_.begin(), sections_.end(),
                    [id](const PackedSection& s) { return s.id == id; })) {
        throw core::InvariantError("cache::PackWriter::add",
                                   "section " + std::to_string(id) + " added twice",
                                   "add each section once");
    }
    PackedSection section{id, {}};
    section.chunks.reserve(chunks.size());
    for (const auto chunk : chunks) {
        section.chunks.push_back(put(chunk));
    }
    sections_.push_back(std::move(section));
}

bool PackWriter::had(std::uint32_t id) const noexcept {
    return std::any_of(previous_.sections.begin(), previous_.sections.end(),
                       [id](const PackedSection& s) { return s.id == id; });
}

void PackWriter::keep(std::uint32_t id) {
    const auto it = std::find_if(previous_.sections.begin(), previous_.sections.end(),
                                 [id](const PackedSection& s) { return s.id == id; });
    if (it == previous_.sections.end()) {
        throw core::InvariantError("cache::PackWriter::keep",
                                   "the previous checkpoint stored no section " +
                                       std::to_string(id),
                                   "ask had() first, or add the section");
    }
    PackedSection kept{id, {}};
    kept.chunks.reserve(it->chunks.size());
    for (const auto& c : it->chunks) {
        const auto known = known_.find(Key{c.hash, c.length});
        if (known == known_.end()) {
            throw core::IoError("cache::PackWriter::keep",
                                "pack '" + previous_.packs[c.pack].file + "' of section " +
                                    std::to_string(id) + " is gone",
                                "checkpoint again: the next one does without it");
        }
        kept.chunks.push_back(known->second);
    }
    sections_.push_back(std::move(kept));
}

void PackWriter::compact() {
    const auto fresh = static_cast<std::uint32_t>(previous_.packs.size());
    std::map<std::uint32_t, core::MappedFile> mapped;
    const auto open = [&](std::uint32_t pack) -> const core::MappedFile& {
        auto it = mapped.find(pack);
        if (it == mapped.end()) {
            auto file = core::MappedFile::map(dir_ / previous_.packs[pack].file);
            if (!file) {
                // It existed when this writer started, under the writer lock.
                throw core::IoError("cache::PackWriter::compact", file.error().problem(),
                                    "integrate a change and checkpoint again, or rebuild");
            }
            it = mapped.emplace(pack, std::move(file).value()).first;
        }
        return it->second;
    };
    std::map<Place, ChunkRef> moved;
    for (auto& s : sections_) {
        for (auto& c : s.chunks) {
            if (c.pack == fresh) {
                continue;
            }
            const Place at{c.pack, c.offset, c.length};
            if (const auto it = moved.find(at); it != moved.end()) {
                c = it->second;
                continue;
            }
            const core::MappedFile& file = open(c.pack);
            const auto view = file.view();
            if (c.offset + c.length > view.size()) {
                throw CacheRejected("cache::PackWriter::compact",
                                    "pack '" + previous_.packs[c.pack].file + "' is shorter than " +
                                        "the chunks the index names");
            }
            ask_for(file, previous_.packs[c.pack].file, c.offset, c.length);
            const ChunkRef copy = append(view.substr(c.offset, c.length), c.hash);
            moved.emplace(at, copy);
            c = copy;
        }
    }
}

PackIndex PackWriter::finish(const FaultHook& fault) {
    const auto fresh = static_cast<std::uint32_t>(previous_.packs.size());
    // Live bytes per old pack this checkpoint still names.
    std::map<std::uint32_t, std::uint64_t> live;
    std::set<Place> counted;
    for (const auto& s : sections_) {
        for (const auto& c : s.chunks) {
            if (c.pack != fresh && counted.emplace(c.pack, c.offset, c.length).second) {
                live[c.pack] += c.length;
            }
        }
    }
    std::uint64_t total = 0;
    std::uint64_t used = 0;
    for (const auto& [pack, bytes] : live) {
        total += previous_.packs[pack].bytes;
        used += bytes;
    }
    if (total != 0 && (total - std::min(used, total)) * 2 > total) {
        compact();
        live.clear();
    }
    PackIndex out;
    std::map<std::uint32_t, std::uint32_t> renumber;
    for (const auto& [pack, bytes] : live) {
        renumber[pack] = static_cast<std::uint32_t>(out.packs.size());
        out.packs.push_back(previous_.packs[pack]);
    }
    if (out_) {
        if (fault) {
            fault("pack");
        }
        fresh_.bytes = out_->size();
        written_ = out_->size();
        out_->commit(fault);
        out_.reset();
        fresh_.identity = core::identify(dir_ / fresh_.file);
        renumber[fresh] = static_cast<std::uint32_t>(out.packs.size());
        out.packs.push_back(fresh_);
    }
    out.sections = std::move(sections_);
    for (auto& s : out.sections) {
        for (auto& c : s.chunks) {
            c.pack = renumber.at(c.pack);
        }
    }
    return out;
}

std::shared_ptr<const CheckpointFile> CheckpointFile::open(const fs::path& dir) {
    // A writer replaces index.ulix and then removes the packs only the old one
    // named: a pack gone between the two reads means a newer index — read it.
    for (int attempt = 1;; ++attempt) {
        try {
            return open_once(dir);
        } catch (const PackGone&) {
            if (attempt == 3) {
                throw;
            }
        }
    }
}

std::shared_ptr<const CheckpointFile> CheckpointFile::open_once(const fs::path& dir) {
    UlixFile index = UlixFile::open(dir / index_file);
    PackIndex packs;
    if (const auto bytes = index.section(packs_section)) {
        packs = decode_pack_index(*bytes);
    }
    std::vector<core::MappedFile> mapped;
    for (auto& p : packs.packs) {
        p.identity = core::identify(dir / p.file); // first: one put there since is not the one read
        auto file = core::MappedFile::map(dir / p.file);
        if (!file) {
            throw PackGone("cache::CheckpointFile::open", file.error().problem());
        }
        ask_for(file.value(), p.file, 0, pack_header);
        const auto view = file.value().view();
        if (view.size() != p.bytes || view.substr(0, pack_magic.size()) !=
                                          std::string_view(pack_magic.data(), pack_magic.size())) {
            throw CacheRejected("cache::CheckpointFile::open",
                                "pack '" + p.file + "' holds " + std::to_string(view.size()) +
                                    " bytes, the index names " + std::to_string(p.bytes) +
                                    " (or bad magic)");
        }
        mapped.push_back(std::move(file).value());
    }
    return std::shared_ptr<const CheckpointFile>(
        new CheckpointFile(std::move(index), std::move(packs), std::move(mapped)));
}

std::string_view CheckpointFile::bytes(const ChunkRef& c) const {
    return mapped_[c.pack].view().substr(c.offset, c.length);
}

void CheckpointFile::verify(const PackedSection& s) const {
    for (const auto& c : s.chunks) {
        ask_for(mapped_[c.pack], packs_.packs[c.pack].file, c.offset, c.length);
        if (core::hash128(bytes(c)) != c.hash) {
            throw CacheRejected("cache::CheckpointFile::verify",
                                "section " + std::to_string(s.id) + ": a chunk in '" +
                                    packs_.packs[c.pack].file + "' at byte " +
                                    std::to_string(c.offset) + " fails its checksum");
        }
    }
}

void CheckpointFile::verify_packs() const {
    for (const auto& s : packs_.sections) {
        verify(s);
    }
}

void CheckpointFile::verify_sections(std::initializer_list<std::uint32_t> ids) const {
    for (const auto id : ids) {
        if (const auto* s = packed(id)) {
            verify(*s);
        }
    }
}

const PackedSection* CheckpointFile::packed(std::uint32_t id) const {
    for (const auto& s : packs_.sections) {
        if (s.id == id) {
            return &s;
        }
    }
    return nullptr;
}

std::optional<std::string_view> CheckpointFile::section(std::uint32_t id) const {
    if (const auto* s = packed(id)) {
        if (s->chunks.size() != 1) {
            throw CacheRejected("cache::CheckpointFile::section",
                                "section " + std::to_string(id) + " has " +
                                    std::to_string(s->chunks.size()) + " chunks, expected one");
        }
        return bytes(s->chunks.front());
    }
    return index_.section(id);
}

std::string_view CheckpointFile::require(std::uint32_t id, std::string_view name) const {
    const auto found = section(id);
    if (!found) {
        throw CacheRejected("cache::CheckpointFile::require", "missing section " +
                                                                  std::string(name) + " (" +
                                                                  std::to_string(id) + ")");
    }
    return *found;
}

std::vector<std::string_view> CheckpointFile::chunks(std::uint32_t id,
                                                     std::string_view name) const {
    std::vector<std::string_view> out;
    if (const auto* s = packed(id)) {
        for (const auto& c : s->chunks) {
            out.push_back(bytes(c));
        }
        return out;
    }
    out.push_back(index_.require(id, name));
    return out;
}

std::uint64_t CheckpointFile::size() const noexcept {
    std::uint64_t n = index_.size();
    for (const auto& p : packs_.packs) {
        n += p.bytes;
    }
    return n;
}

} // namespace ulsp::cache
