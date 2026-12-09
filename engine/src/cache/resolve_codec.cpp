#include "engine/cache/resolve_codec.hpp"

#include "analysis/support/strings.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::cache {
namespace {

using analysis::resolve::FileId;

constexpr std::uint8_t external_flag = 1U << 0U;
constexpr std::uint8_t wildcard_flag = 1U << 1U;
constexpr std::uint8_t declaring_only_flag = 1U << 2U;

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

} // namespace

struct ResolutionEncoder::State {
    Strings strings;
    ByteWriter body;
    std::uint32_t files = 0;
};

ResolutionEncoder::ResolutionEncoder() : state_(std::make_unique<State>()) {}

ResolutionEncoder::~ResolutionEncoder() = default;

// Per file: imports, consulted names, import stems and resolution counts.
void ResolutionEncoder::add(const analysis::resolve::FileResolution& r) {
    auto& strings = state_->strings;
    auto& body = state_->body;
    ++state_->files;
    body.varint(r.imports.size());
    for (const auto& im : r.imports) {
        columns::put_column(body, im.targets);
        body.u8(static_cast<std::uint8_t>((im.external ? external_flag : 0U) |
                                          (im.wildcard ? wildcard_flag : 0U) |
                                          (im.declaring_only ? declaring_only_flag : 0U)));
        body.varint(strings.id(im.original));
        body.varint(strings.id(im.implicit_binding));
    }
    write_id_set(body, strings, r.consulted);
    write_ids(body, strings, r.import_stems);
    body.varint(r.parked);
    body.varint(r.over_cap);
    body.varint(r.external);
}

std::string ResolutionEncoder::finish() {
    ByteWriter out;
    state_->strings.write(out);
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
    // A file takes at least: imports 1, two name lists 2, counts 3.
    std::vector<analysis::resolve::FileResolution> out(r.count(1 + 2 + 3));
    const auto files = static_cast<FileId>(out.size());
    const auto check_file = [&](FileId f) {
        if (f >= files) {
            r.fail("file " + std::to_string(f) + " of " + std::to_string(files));
        }
    };
    const auto count32 = [&](const char* what) {
        const auto v = r.varint();
        if (v > 0xffffffffU) {
            r.fail(std::string(what) + " " + std::to_string(v) + " does not fit 32 bits");
        }
        return static_cast<std::uint32_t>(v);
    };
    for (auto& res : out) {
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
