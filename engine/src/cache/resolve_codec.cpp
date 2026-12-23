#include "engine/cache/resolve_codec.hpp"

#include "analysis/support/strings.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"

#include <algorithm>
#include <tuple>
#include <utility>

namespace ulsp::cache {
namespace {

using analysis::resolve::FileId;
using analysis::resolve::ResolvedEdge;

constexpr std::uint8_t external_flag = 1U << 0U;
constexpr std::uint8_t wildcard_flag = 1U << 1U;
constexpr std::uint8_t declaring_only_flag = 1U << 2U;
constexpr auto last_edge_kind = static_cast<std::uint8_t>(analysis::graph::kLastEdgeKind);
constexpr auto last_provenance =
    static_cast<std::uint8_t>(analysis::graph::Provenance::synthesized);
// An edge's kind and provenance share a byte: bits 0-4 the kind, 5-6 the provenance.
constexpr unsigned provenance_shift = 5;
static_assert(last_edge_kind < (1U << provenance_shift) &&
                  last_provenance < (1U << (8U - provenance_shift)),
              "an edge kind or provenance outgrew its bits in RESOLVE's edge tag");

/// A set of candidates is this many targets at most, and a longer list several sets:
/// what a file of the section can make a reader allocate stays a multiple of its bytes.
constexpr std::size_t max_set = 1024;

/// A table of distinct strings, each once: the names, and the encoded candidate sets.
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

/// A set of names: ascending ids, so each is a small gap from the last.
void write_id_set(ByteWriter& w, Strings& strings, const std::vector<std::string>& names) {
    std::vector<std::uint64_t> ids;
    ids.reserve(names.size());
    for (const auto& n : names) {
        ids.push_back(strings.id(n));
    }
    std::ranges::sort(ids);
    columns::put_column(w, ids);
}

std::uint8_t tag_of(const ResolvedEdge& e) {
    return static_cast<std::uint8_t>(static_cast<unsigned>(e.kind) |
                                     (static_cast<unsigned>(e.provenance) << provenance_shift));
}

/// One reference's candidates, or several's that agree on source, tag and count.
bool same_set(const ResolvedEdge& a, const ResolvedEdge& b) {
    return a.from_def == b.from_def && tag_of(a) == tag_of(b) && a.candidates == b.candidates;
}

/// The targets of `edges`, one set: what the files of a section refer to by number.
std::string encode_set(std::span<const ResolvedEdge> edges) {
    std::vector<std::uint64_t> files;
    std::vector<std::uint32_t> defs;
    for (const auto& e : edges) {
        files.push_back(e.to.file);
        defs.push_back(e.to.def);
    }
    ByteWriter w;
    w.u8(tag_of(edges.front()));
    w.varint(edges.front().candidates);
    columns::put_column(w, files); // ascending, so as gaps
    columns::put_column(w, defs);
    return w.take();
}

/// The order a file's edges are kept in (analysis/src/resolve/records.hpp).
constexpr auto edge_order = [](const ResolvedEdge& e) {
    return std::tuple{e.from_def, e.to.file, e.to.def, e.kind, e.provenance, e.candidates};
};

} // namespace

struct ResolutionEncoder::State {
    Strings strings;
    Strings sets;
    ByteWriter body;
    std::uint32_t files = 0;
};

ResolutionEncoder::ResolutionEncoder() : state_(std::make_unique<State>()) {}

ResolutionEncoder::~ResolutionEncoder() = default;

// Per file: imports, then the edges without candidates as columns — `from` ascending
// (edges are sorted), so as gaps; a target in the file itself as 0, another as its id + 1
// — then the candidate edges, as the source and the number of each set of them; then the
// consulted names as a set, the import stems in order, the counts.
//
// A set is stored once: thousands of functions use a name like `status_code`, and each
// has an edge to every definition of it.
void ResolutionEncoder::add(const analysis::resolve::FileResolution& r) {
    auto& strings = state_->strings;
    auto& body = state_->body;
    const FileId self = state_->files++;
    body.varint(r.imports.size());
    for (const auto& im : r.imports) {
        columns::put_column(body, im.targets);
        body.u8(static_cast<std::uint8_t>((im.external ? external_flag : 0U) |
                                          (im.wildcard ? wildcard_flag : 0U) |
                                          (im.declaring_only ? declaring_only_flag : 0U)));
        body.varint(strings.id(im.original));
        body.varint(strings.id(im.implicit_binding));
    }
    std::vector<std::uint64_t> from;
    std::vector<std::uint32_t> to_file;
    std::vector<std::uint32_t> to_def;
    std::vector<std::uint8_t> tag;
    std::vector<ResolvedEdge> candidates;
    for (const ResolvedEdge& e : r.edges) {
        if (e.candidates != 0) {
            candidates.push_back(e);
            continue;
        }
        from.push_back(e.from_def);
        to_file.push_back(e.to.file == self ? 0 : e.to.file + 1);
        to_def.push_back(e.to.def);
        tag.push_back(tag_of(e));
    }
    columns::put_column(body, from);
    columns::put_column(body, to_file);
    columns::put_column(body, to_def);
    columns::put_column(body, tag);
    std::ranges::sort(candidates, {}, [](const ResolvedEdge& e) {
        return std::tuple{e.from_def, tag_of(e), e.candidates, e.to.file, e.to.def};
    });
    std::vector<std::uint64_t> set_from;
    std::vector<std::uint32_t> set;
    for (std::span<const ResolvedEdge> rest(candidates); !rest.empty();) {
        std::size_t n = 1;
        while (n < rest.size() && n < max_set && same_set(rest[n], rest.front())) {
            ++n;
        }
        set_from.push_back(rest.front().from_def);
        set.push_back(state_->sets.id(encode_set(rest.first(n))));
        rest = rest.subspan(n);
    }
    columns::put_column(body, set_from);
    columns::put_column(body, set);
    write_id_set(body, strings, r.consulted);
    write_ids(body, strings, r.import_stems);
    body.varint(r.parked);
    body.varint(r.over_cap);
    body.varint(r.external);
}

std::string ResolutionEncoder::finish() {
    ByteWriter out;
    state_->strings.write(out);
    state_->sets.write(out);
    out.u32(state_->files);
    std::string bytes = out.take();
    bytes += state_->body.take();
    state_ = std::make_unique<State>();
    return encode_cold_block(bytes);
}

std::string encode_resolutions(std::span<const analysis::resolve::FileResolution> resolutions) {
    ResolutionEncoder encoder;
    for (const auto& p : resolutions) {
        encoder.add(p);
    }
    return encoder.finish();
}

std::vector<analysis::resolve::FileResolution> decode_resolutions(std::string_view bytes) {
    std::string scratch;
    ByteReader r(decode_cold_block(bytes, scratch), "RESOLVE");
    std::vector<std::string_view> strings(r.count(1));
    for (auto& s : strings) {
        s = r.str();
    }
    const auto string_at = [&](std::uint64_t at) {
        if (at >= strings.size()) {
            r.fail("string " + std::to_string(at) + " of " + std::to_string(strings.size()));
        }
        return strings[at];
    };
    const auto names = [&] {
        const auto ids = columns::get_column<std::uint32_t>(r);
        std::vector<std::string> out;
        out.reserve(ids.size());
        for (const auto i : ids) {
            out.emplace_back(string_at(i));
        }
        return out;
    };
    const auto name_set = [&] { // sorted by name, as FileResolution::consulted is
        const auto ids = columns::get_column<std::uint64_t>(r);
        std::vector<std::string_view> views;
        views.reserve(ids.size());
        for (const auto i : ids) {
            views.push_back(string_at(i));
        }
        std::ranges::sort(views);
        return std::vector<std::string>(views.begin(), views.end());
    };
    std::vector<std::string_view> encoded_sets(r.count(1));
    for (auto& s : encoded_sets) {
        s = r.str();
    }
    // A file takes at least: imports 1, six edge columns 6, two name lists 2, counts 3.
    std::vector<analysis::resolve::FileResolution> out(r.count(1 + 6 + 2 + 3));
    const auto files = static_cast<FileId>(out.size());
    const auto check_file = [&](std::uint64_t f) {
        if (f >= files) {
            r.fail("file " + std::to_string(f) + " of " + std::to_string(files));
        }
        return static_cast<FileId>(f);
    };
    const auto edge = [&](std::uint64_t from, FileId to_file, std::uint32_t to_def,
                          std::uint8_t tag) {
        const unsigned kind = tag & ((1U << provenance_shift) - 1U);
        const unsigned provenance = static_cast<unsigned>(tag) >> provenance_shift;
        if (kind > last_edge_kind || provenance > last_provenance || from > 0xffffffffU) {
            r.fail("edge tag " + std::to_string(tag) + " or source " + std::to_string(from) +
                   " out of range");
        }
        return ResolvedEdge{.from_def = static_cast<std::uint32_t>(from),
                            .to = {to_file, to_def},
                            .kind = static_cast<analysis::graph::EdgeKind>(kind),
                            .provenance = static_cast<analysis::graph::Provenance>(provenance)};
    };
    std::vector<std::vector<ResolvedEdge>> sets; // with no source yet
    sets.reserve(encoded_sets.size());
    for (const auto encoded : encoded_sets) {
        ByteReader in(encoded, "RESOLVE candidate set");
        const auto tag = in.u8();
        const auto candidates = in.varint();
        const auto to_file = columns::get_column<std::uint64_t>(in);
        const auto to_def = columns::get_column<std::uint32_t>(in);
        in.expect_done();
        if (candidates == 0 || candidates > 0xffffU || to_file.empty() ||
            to_file.size() > max_set || to_def.size() != to_file.size()) {
            in.fail(std::to_string(to_file.size()) + " files and " + std::to_string(to_def.size()) +
                    " definitions of " + std::to_string(candidates) + " candidates");
        }
        auto& set = sets.emplace_back();
        set.reserve(to_file.size());
        for (std::size_t i = 0; i < to_file.size(); ++i) {
            set.push_back(edge(0, check_file(to_file[i]), to_def[i], tag));
            set.back().candidates = static_cast<std::uint16_t>(candidates);
        }
    }
    const auto count32 = [&](const char* what) {
        const auto v = r.varint();
        if (v > 0xffffffffU) {
            r.fail(std::string(what) + " " + std::to_string(v) + " does not fit 32 bits");
        }
        return static_cast<std::uint32_t>(v);
    };
    for (FileId self = 0; self < files; ++self) {
        auto& res = out[self];
        res.imports.resize(r.varcount(1 + 1 + 1 + 1));
        for (auto& im : res.imports) {
            im.targets = columns::get_column<FileId>(r);
            for (const auto t : im.targets) {
                check_file(t);
            }
            const auto flags = r.u8();
            im.external = (flags & external_flag) != 0;
            im.wildcard = (flags & wildcard_flag) != 0;
            im.declaring_only = (flags & declaring_only_flag) != 0;
            im.original = std::string(string_at(r.varint()));
            im.implicit_binding = std::string(string_at(r.varint()));
        }
        const auto from = columns::get_column<std::uint64_t>(r);
        const auto to_file = columns::get_column<std::uint32_t>(r);
        const auto to_def = columns::get_column<std::uint32_t>(r);
        const auto tag = columns::get_column<std::uint8_t>(r);
        const auto set_from = columns::get_column<std::uint64_t>(r);
        const auto set = columns::get_column<std::uint32_t>(r);
        const auto n = from.size();
        if (to_file.size() != n || to_def.size() != n || tag.size() != n ||
            set.size() != set_from.size()) {
            r.fail("edge columns differ in length");
        }
        auto edges = n;
        for (const auto s : set) {
            if (s >= sets.size()) {
                r.fail("candidate set " + std::to_string(s) + " of " + std::to_string(sets.size()));
            }
            edges += sets[s].size();
        }
        res.edges.reserve(edges);
        for (std::size_t i = 0; i < n; ++i) {
            const FileId to = to_file[i] == 0 ? self : check_file(to_file[i] - 1);
            res.edges.push_back(edge(from[i], to, to_def[i], tag[i]));
        }
        for (std::size_t i = 0; i < set.size(); ++i) {
            if (set_from[i] > 0xffffffffU) {
                r.fail("a candidate set of source " + std::to_string(set_from[i]));
            }
            for (ResolvedEdge e : sets[set[i]]) {
                e.from_def = static_cast<std::uint32_t>(set_from[i]);
                res.edges.push_back(e);
            }
        }
        std::ranges::sort(res.edges, {}, edge_order);
        res.consulted = name_set();
        res.import_stems = names();
        res.parked = count32("parked");
        res.over_cap = count32("over-cap");
        res.external = count32("external");
    }
    r.expect_done();
    return out;
}

} // namespace ulsp::cache
