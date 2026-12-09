#include "engine/cache/resolve_codec.hpp"

#include "analysis/support/strings.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/column_codec.hpp"

#include <utility>

namespace ulsp::cache {
namespace {

using analysis::resolve::FileId;
using analysis::resolve::ResolvedEdge;

constexpr std::uint8_t external_flag = 1U << 0U;
constexpr std::uint8_t wildcard_flag = 1U << 1U;
constexpr std::uint8_t declaring_only_flag = 1U << 2U;
constexpr auto last_edge_kind = static_cast<std::uint8_t>(analysis::graph::EdgeKind::co_changes);
constexpr auto last_provenance =
    static_cast<std::uint8_t>(analysis::graph::Provenance::synthesized);

/// The section's string table: each distinct name once.
class Strings {
public:
    std::uint32_t id(std::string_view s) {
        const auto [it, added] =
            ids_.try_emplace(std::string(s), static_cast<std::uint32_t>(list_.size()));
        if (added) {
            list_.emplace_back(s);
        }
        return it->second;
    }

    void write(ByteWriter& w) const {
        w.u32(static_cast<std::uint32_t>(list_.size()));
        for (const auto& s : list_) {
            w.str(s);
        }
    }

private:
    analysis::StringMap<std::uint32_t> ids_;
    std::vector<std::string> list_;
};

void write_ids(ByteWriter& w, Strings& strings, const std::vector<std::string>& names) {
    std::vector<std::uint32_t> ids;
    ids.reserve(names.size());
    for (const auto& n : names) {
        ids.push_back(strings.id(n));
    }
    columns::put_column(w, ids);
}

} // namespace

struct ResolutionEncoder::State {
    Strings strings;
    ByteWriter body;
    std::uint32_t files = 0;
};

ResolutionEncoder::ResolutionEncoder() : state_(std::make_unique<State>()) {}

ResolutionEncoder::~ResolutionEncoder() = default;

void ResolutionEncoder::add(const analysis::resolve::FileResolution& r) {
    auto& strings = state_->strings;
    auto& body = state_->body;
    ++state_->files;
    body.u32(static_cast<std::uint32_t>(r.imports.size()));
    for (const auto& im : r.imports) {
        columns::put_column(body, im.targets);
        body.u8(static_cast<std::uint8_t>((im.external ? external_flag : 0U) |
                                          (im.wildcard ? wildcard_flag : 0U) |
                                          (im.declaring_only ? declaring_only_flag : 0U)));
        body.u32(strings.id(im.original));
        body.u32(strings.id(im.implicit_binding));
    }
    const auto n = r.edges.size();
    std::vector<std::uint32_t> from(n);
    std::vector<std::uint32_t> to_file(n);
    std::vector<std::uint32_t> to_def(n);
    std::vector<std::uint8_t> kind(n);
    std::vector<std::uint8_t> provenance(n);
    std::vector<std::uint32_t> candidates(n);
    for (std::size_t i = 0; i < n; ++i) {
        const ResolvedEdge& e = r.edges[i];
        from[i] = e.from_def;
        to_file[i] = e.to.file;
        to_def[i] = e.to.def;
        kind[i] = static_cast<std::uint8_t>(e.kind);
        provenance[i] = static_cast<std::uint8_t>(e.provenance);
        candidates[i] = e.candidates;
    }
    columns::put_column(body, from);
    columns::put_column(body, to_file);
    columns::put_column(body, to_def);
    columns::put_column(body, kind);
    columns::put_column(body, provenance);
    columns::put_column(body, candidates);
    write_ids(body, strings, r.consulted);
    write_ids(body, strings, r.import_stems);
    body.u32(r.parked);
    body.u32(r.over_cap);
    body.u32(r.external);
}

std::string ResolutionEncoder::finish() {
    ByteWriter out;
    state_->strings.write(out);
    out.u32(state_->files);
    std::string bytes = out.take();
    bytes += state_->body.take();
    state_ = std::make_unique<State>();
    return bytes;
}

std::string encode_resolutions(std::span<const analysis::resolve::FileResolution> resolutions) {
    ResolutionEncoder encoder;
    for (const auto& p : resolutions) {
        encoder.add(p);
    }
    return encoder.finish();
}

std::vector<analysis::resolve::FileResolution> decode_resolutions(std::string_view bytes) {
    ByteReader r(bytes, "RESOLVE");
    std::vector<std::string_view> strings(r.count(4));
    for (auto& s : strings) {
        s = r.str();
    }
    const auto string_at = [&](std::uint32_t id) {
        if (id >= strings.size()) {
            r.fail("string " + std::to_string(id) + " of " + std::to_string(strings.size()));
        }
        return strings[id];
    };
    const auto names = [&] {
        const auto ids = columns::get_column<std::uint32_t>(r);
        std::vector<std::string> out;
        out.reserve(ids.size());
        for (const auto id : ids) {
            out.emplace_back(string_at(id));
        }
        return out;
    };
    std::vector<analysis::resolve::FileResolution> out(r.count(std::size_t{4} * 11));
    const auto files = static_cast<FileId>(out.size());
    const auto check_file = [&](FileId f) {
        if (f >= files) {
            r.fail("file " + std::to_string(f) + " of " + std::to_string(files));
        }
    };
    for (auto& res : out) {
        res.imports.resize(r.count(4 + 1 + 8));
        for (auto& im : res.imports) {
            im.targets = columns::get_column<FileId>(r);
            for (const auto t : im.targets) {
                check_file(t);
            }
            const auto flags = r.u8();
            im.external = (flags & external_flag) != 0;
            im.wildcard = (flags & wildcard_flag) != 0;
            im.declaring_only = (flags & declaring_only_flag) != 0;
            im.original = std::string(string_at(r.u32()));
            im.implicit_binding = std::string(string_at(r.u32()));
        }
        const auto from = columns::get_column<std::uint32_t>(r);
        const auto to_file = columns::get_column<std::uint32_t>(r);
        const auto to_def = columns::get_column<std::uint32_t>(r);
        const auto kind = columns::get_column<std::uint8_t>(r);
        const auto provenance = columns::get_column<std::uint8_t>(r);
        const auto candidates = columns::get_column<std::uint32_t>(r);
        const auto n = from.size();
        if (to_file.size() != n || to_def.size() != n || kind.size() != n ||
            provenance.size() != n || candidates.size() != n) {
            r.fail("edge columns differ in length");
        }
        res.edges.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            check_file(to_file[i]);
            if (kind[i] > last_edge_kind || provenance[i] > last_provenance) {
                r.fail("edge kind " + std::to_string(kind[i]) + " / provenance " +
                       std::to_string(provenance[i]) + " out of range");
            }
            res.edges[i] = {.from_def = from[i],
                            .to = {to_file[i], to_def[i]},
                            .kind = static_cast<analysis::graph::EdgeKind>(kind[i]),
                            .provenance = static_cast<analysis::graph::Provenance>(provenance[i]),
                            .candidates = candidates[i]};
        }
        res.consulted = names();
        res.import_stems = names();
        res.parked = r.u32();
        res.over_cap = r.u32();
        res.external = r.u32();
    }
    r.expect_done();
    return out;
}

} // namespace ulsp::cache
