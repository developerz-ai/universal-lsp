#include "engine/cache/stored_resolutions.hpp"

#include "cache/resolve_layout.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"

#include <algorithm>
#include <string>
#include <tuple>
#include <utility>

namespace ulsp::cache {
namespace {

using namespace resolve_layout;
using analysis::resolve::FileId;
using analysis::resolve::FileResolution;
using analysis::resolve::ResolvedEdge;

/// The order a file's edges are kept in (analysis/src/resolve/records.hpp).
constexpr auto edge_order = [](const ResolvedEdge& e) {
    return std::tuple{e.from_def, e.to.file, e.to.def, e.kind, e.provenance, e.candidates};
};

std::uint32_t below(const ByteReader& in, std::uint64_t at, std::size_t count, const char* what) {
    if (at >= count) {
        in.fail(std::string(what) + " " + std::to_string(at) + " of " + std::to_string(count));
    }
    return static_cast<std::uint32_t>(at);
}

ResolvedEdge edge_of(const ByteReader& in, std::uint64_t from, FileId to_file, std::uint32_t to_def,
                     std::uint8_t tag) {
    const unsigned kind = tag & ((1U << provenance_shift) - 1U);
    const unsigned provenance = static_cast<unsigned>(tag) >> provenance_shift;
    if (kind > last_edge_kind || provenance > last_provenance || from > 0xffffffffU) {
        in.fail("edge tag " + std::to_string(tag) + " or source " + std::to_string(from) +
                " out of range");
    }
    return {.from_def = static_cast<std::uint32_t>(from),
            .to = {to_file, to_def},
            .kind = static_cast<analysis::graph::EdgeKind>(kind),
            .provenance = static_cast<analysis::graph::Provenance>(provenance)};
}

/// Adds the edges from `from` to each target of an encoded set.
void append_set(std::string_view encoded, std::uint64_t from, FileId files,
                std::vector<ResolvedEdge>& edges) {
    ByteReader in(encoded, "RESOLVE candidate set");
    const auto tag = in.u8();
    const auto candidates = in.varint();
    const auto to_file = columns::get_column<std::uint64_t>(in);
    const auto to_def = columns::get_column<std::uint32_t>(in);
    in.expect_done();
    if (candidates == 0 || candidates > 0xffffU || to_file.empty() || to_file.size() > max_set ||
        to_def.size() != to_file.size()) {
        in.fail(std::to_string(to_file.size()) + " files and " + std::to_string(to_def.size()) +
                " definitions of " + std::to_string(candidates) + " candidates");
    }
    for (std::size_t i = 0; i < to_file.size(); ++i) {
        edges.push_back(edge_of(in, from, below(in, to_file[i], files, "file"), to_def[i], tag));
        edges.back().candidates = static_cast<std::uint16_t>(candidates);
    }
}

std::vector<std::string_view> read_table(ByteReader& in) {
    std::vector<std::string_view> table(in.count(1));
    for (auto& s : table) {
        s = in.str();
    }
    return table;
}

double unused(const std::vector<bool>& used) {
    return used.empty() ? 0.0
                        : static_cast<double>(std::ranges::count(used, false)) /
                              static_cast<double>(used.size());
}

} // namespace

StoredResolutions::Files
StoredResolutions::by_string(std::size_t strings,
                             std::span<const std::pair<std::uint32_t, FileId>> uses) {
    Files out;
    out.first.assign(strings + 1, 0);
    for (const auto& [string, file] : uses) {
        ++out.first[string + 1];
    }
    for (std::size_t s = 0; s < strings; ++s) {
        out.first[s + 1] += out.first[s];
    }
    out.files.resize(uses.size());
    auto next = out.first;
    for (const auto& [string, file] : uses) { // by file, so each string's files ascend
        out.files[next[string]++] = file;
    }
    return out;
}

StoredResolutions::StoredResolutions(std::string_view section, std::shared_ptr<const void> keep)
    : keep_(std::move(keep)) {
    bytes_ = decode_cold_block(section, text_);
    ByteReader in(bytes_, "RESOLVE");
    strings_ = read_table(in);
    sets_ = read_table(in);
    numbers_ = core::StringIndex(static_cast<std::uint32_t>(strings_.size()),
                                 [this](std::uint32_t id) { return strings_[id]; });
    std::vector<bool> named(strings_.size());
    std::vector<bool> used(sets_.size());
    std::vector<std::pair<std::uint32_t, FileId>> consulted;
    std::vector<std::pair<std::uint32_t, FileId>> stems;
    const auto name = [&](std::uint64_t at) {
        const auto id = below(in, at, strings_.size(), "string");
        named[id] = true;
        return id;
    };
    const auto files = in.count(min_file);
    body_at_.reserve(std::size_t{files} + 1);
    std::vector<std::uint64_t> ids;
    std::vector<std::uint32_t> numbers;
    for (FileId file = 0; file < files; ++file) {
        body_at_.push_back(in.at());
        for (auto imports = in.varcount(min_import); imports != 0; --imports) {
            skip_numbers(in);
            in.skip(1);
            name(in.varint());
            name(in.varint());
        }
        skip_numbers(in); // from
        skip_numbers(in); // to_file
        skip_numbers(in); // to_def
        skip_bytes(in);   // tag
        skip_numbers(in); // set_from
        numbers.clear();
        columns::get_column(in, numbers);
        for (const auto set : numbers) {
            used[below(in, set, sets_.size(), "candidate set")] = true;
        }
        ids.clear();
        columns::get_column(in, ids);
        for (const auto id : ids) {
            consulted.emplace_back(name(id), file);
        }
        numbers.clear();
        columns::get_column(in, numbers);
        std::ranges::sort(numbers);
        const auto again = std::ranges::unique(numbers); // two imports of one stem
        numbers.erase(again.begin(), again.end());
        for (const auto id : numbers) {
            stems.emplace_back(name(id), file);
        }
        in.skip_varints(3);
    }
    in.expect_done();
    body_at_.push_back(in.at());
    consulting_ = by_string(strings_.size(), consulted);
    waiting_ = by_string(strings_.size(), stems);
    garbage_ = std::max(unused(named), unused(used));
}

std::optional<std::uint32_t> StoredResolutions::string(std::string_view s) const {
    return numbers_.find(s, [this](std::uint32_t id) { return strings_[id]; });
}

std::span<const FileId> StoredResolutions::consulting(std::string_view name) const {
    const auto id = string(name);
    return id ? consulting_.of(*id) : std::span<const FileId>{};
}

std::span<const FileId> StoredResolutions::waiting(std::string_view stem) const {
    const auto id = string(stem);
    return id ? waiting_.of(*id) : std::span<const FileId>{};
}

FileResolution StoredResolutions::resolution(FileId self) const {
    ByteReader in(body(self), "RESOLVE");
    const auto count32 = [&](const char* what) {
        const auto v = in.varint();
        if (v > 0xffffffffU) {
            in.fail(std::string(what) + " " + std::to_string(v) + " does not fit 32 bits");
        }
        return static_cast<std::uint32_t>(v);
    };
    const auto string_at = [&](std::uint64_t at) {
        return strings_[below(in, at, strings_.size(), "string")];
    };
    FileResolution res;
    res.imports.resize(in.varcount(min_import));
    for (auto& im : res.imports) {
        im.targets = columns::get_column<FileId>(in);
        for (const auto target : im.targets) {
            below(in, target, files(), "file");
        }
        const auto flags = in.u8();
        im.external = (flags & external_flag) != 0;
        im.wildcard = (flags & wildcard_flag) != 0;
        im.declaring_only = (flags & declaring_only_flag) != 0;
        im.perhaps = (flags & perhaps_flag) != 0;
        im.original = std::string(string_at(in.varint()));
        im.implicit_binding = std::string(string_at(in.varint()));
    }
    const auto from = columns::get_column<std::uint64_t>(in);
    const auto to_file = columns::get_column<std::uint32_t>(in);
    const auto to_def = columns::get_column<std::uint32_t>(in);
    const auto tag = columns::get_column<std::uint8_t>(in);
    const auto set_from = columns::get_column<std::uint64_t>(in);
    const auto set = columns::get_column<std::uint32_t>(in);
    if (to_file.size() != from.size() || to_def.size() != from.size() ||
        tag.size() != from.size() || set.size() != set_from.size()) {
        in.fail("edge columns differ in length");
    }
    for (std::size_t i = 0; i < from.size(); ++i) {
        const auto to = to_file[i] == 0 ? self : below(in, to_file[i] - 1, files(), "file");
        res.edges.push_back(edge_of(in, from[i], to, to_def[i], tag[i]));
    }
    for (std::size_t i = 0; i < set.size(); ++i) {
        append_set(sets_[below(in, set[i], sets_.size(), "candidate set")], set_from[i], files(),
                   res.edges);
    }
    std::ranges::sort(res.edges, {}, edge_order);
    for (const auto id : columns::get_column<std::uint64_t>(in)) {
        res.consulted.emplace_back(string_at(id));
    }
    std::ranges::sort(res.consulted); // as FileResolution has them
    for (const auto id : columns::get_column<std::uint32_t>(in)) {
        res.import_stems.emplace_back(string_at(id));
    }
    res.parked = count32("parked");
    res.over_cap = count32("over-cap");
    res.external = count32("external");
    in.expect_done();
    return res;
}

} // namespace ulsp::cache
