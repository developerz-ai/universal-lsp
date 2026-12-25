#include "engine/cache/resolve_codec.hpp"

#include "analysis/support/strings.hpp"
#include "cache/resolve_layout.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/column_codec.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <optional>
#include <tuple>
#include <utility>

namespace ulsp::cache {
namespace {

using namespace resolve_layout;
using analysis::resolve::FileId;
using analysis::resolve::kNoFile;
using analysis::resolve::ResolvedEdge;

constexpr std::uint32_t unnumbered = 0xffffffffU;

/// Once this share of the kept section's strings or sets is named by nobody, all are numbered
/// anew.
constexpr double most_garbage = 0.25;

/// A table of distinct strings, each once: the names, and the encoded candidate sets.
class Table {
public:
    Table() = default;

    /// Starts with `kept`, by their numbers there.
    explicit Table(std::span<const std::string_view> kept) : kept_(kept) {}

    std::uint32_t id(std::string_view s) {
        if (!kept_.empty()) {
            const auto text = [this](std::uint32_t id) { return kept_[id]; };
            if (!kept_ids_) {
                kept_ids_.emplace(static_cast<std::uint32_t>(kept_.size()), text);
            }
            if (const auto known = kept_ids_->find(s, text)) {
                return *known;
            }
        }
        const auto next = static_cast<std::uint32_t>(kept_.size() + added_.size());
        const auto [it, added] = ids_.try_emplace(std::string(s), next);
        if (added) {
            added_.push_back(it->first);
        }
        return it->second;
    }

    /// What write() takes, at most.
    std::size_t bytes() const {
        std::size_t out =
            sizeof(std::uint32_t) + (kept_.size() + added_.size()) * ByteWriter::longest_length;
        for (const auto s : kept_) {
            out += s.size();
        }
        for (const auto& s : added_) {
            out += s.size();
        }
        return out;
    }

    void write(ByteWriter& w) const {
        w.u32(static_cast<std::uint32_t>(kept_.size() + added_.size()));
        for (const auto s : kept_) {
            w.str(s);
        }
        for (const auto& s : added_) {
            w.str(s);
        }
    }

private:
    std::span<const std::string_view> kept_;
    std::optional<core::StringIndex> kept_ids_;
    analysis::StringMap<std::uint32_t> ids_;
    std::vector<std::string> added_;
};

/// A set of names: ascending ids, so each is a small gap from the last.
void write_id_set(ByteWriter& w, std::vector<std::uint64_t> ids) {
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

bool same_places(std::span<const FileId> moved) {
    for (FileId file = 0; file < moved.size(); ++file) {
        if (moved[file] != file) {
            return false;
        }
    }
    return true;
}

} // namespace

class ResolutionEncoder::State {
public:
    State() = default;

    State(std::shared_ptr<const StoredResolutions> stored, std::vector<FileId> moved)
        : stored_(std::move(stored)), moved_(std::move(moved)),
          as_written_(same_places(moved_) && stored_->garbage() <= most_garbage) {
        if (moved_.size() != stored_->files()) {
            throw core::InvariantError("cache::ResolutionEncoder",
                                       std::to_string(moved_.size()) + " places for " +
                                           std::to_string(stored_->files()) + " files",
                                       "say where each file of the kept section is now");
        }
        if (as_written_) {
            strings_ = Table(stored_->strings());
            sets_ = Table(stored_->sets());
        } else {
            string_now_.assign(stored_->strings().size(), unnumbered);
            set_now_.assign(stored_->sets().size(), unnumbered);
        }
        body_.reserve(stored_->body_bytes() + stored_->body_bytes() / 8); // and what is new
    }

    void add(const analysis::resolve::FileResolution& r);

    void keep(FileId file) {
        ++files_;
        if (as_written_) {
            body_.copy(stored_->body(file));
        } else {
            renumber(file);
        }
    }

    std::string finish() {
        ByteWriter out;
        out.reserve(strings_.bytes() + sets_.bytes() + sizeof(files_) + body_.size());
        strings_.write(out);
        sets_.write(out);
        out.u32(files_);
        out.copy(body_.take());
        return encode_cold_block(out.take());
    }

private:
    void add_candidates(std::vector<ResolvedEdge> candidates);
    /// Copies a kept file's part, but for the numbers in it.
    void renumber(FileId file);

    std::uint64_t string_now(std::uint64_t old) {
        auto& now = string_now_.at(old);
        if (now == unnumbered) {
            now = strings_.id(stored_->strings()[old]);
        }
        return now;
    }

    std::uint32_t set_now(std::uint32_t old);

    FileId file_now(std::uint64_t old) const {
        if (old >= moved_.size() || moved_[old] == kNoFile) {
            throw core::InvariantError("cache::ResolutionEncoder",
                                       "a kept resolution names file " + std::to_string(old) +
                                           ", which is gone",
                                       "resolve again whoever had an edge to a removed file");
        }
        return moved_[old];
    }

    std::shared_ptr<const StoredResolutions> stored_;
    std::vector<FileId> moved_;
    /// No number of the kept section changes: its parts are copied as they are.
    bool as_written_ = false;
    /// By number in the kept section, that in this one: given at the first use, so whatever
    /// nobody uses is left out.
    std::vector<std::uint32_t> string_now_;
    std::vector<std::uint32_t> set_now_;
    Table strings_;
    Table sets_;
    ByteWriter body_;
    FileId files_ = 0;
};

// Per file: imports, then the edges without candidates as columns — `from` ascending
// (edges are sorted), so as gaps; a target in the file itself as 0, another as its id + 1
// — then the candidate edges, as the source and the number of each set of them; then the
// consulted names as a set, the import stems in order, the counts.
//
// A set is stored once: thousands of functions use a name like `status_code`, and each
// has an edge to every definition of it.
void ResolutionEncoder::State::add(const analysis::resolve::FileResolution& r) {
    const FileId self = files_++;
    body_.varint(r.imports.size());
    for (const auto& im : r.imports) {
        columns::put_column(body_, im.targets);
        body_.u8(static_cast<std::uint8_t>((im.external ? external_flag : 0U) |
                                           (im.wildcard ? wildcard_flag : 0U) |
                                           (im.declaring_only ? declaring_only_flag : 0U)));
        body_.varint(strings_.id(im.original));
        body_.varint(strings_.id(im.implicit_binding));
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
    columns::put_column(body_, from);
    columns::put_column(body_, to_file);
    columns::put_column(body_, to_def);
    columns::put_column(body_, tag);
    add_candidates(std::move(candidates));
    std::vector<std::uint64_t> consulted;
    consulted.reserve(r.consulted.size());
    for (const auto& name : r.consulted) {
        consulted.push_back(strings_.id(name));
    }
    write_id_set(body_, std::move(consulted));
    std::vector<std::uint32_t> stems;
    stems.reserve(r.import_stems.size());
    for (const auto& stem : r.import_stems) {
        stems.push_back(strings_.id(stem));
    }
    columns::put_column(body_, stems);
    body_.varint(r.parked);
    body_.varint(r.over_cap);
    body_.varint(r.external);
}

void ResolutionEncoder::State::add_candidates(std::vector<ResolvedEdge> candidates) {
    std::ranges::sort(candidates, {}, [](const ResolvedEdge& e) {
        return std::tuple{e.from_def, tag_of(e), e.candidates, e.to.file, e.to.def};
    });
    std::vector<std::uint64_t> from;
    std::vector<std::uint32_t> set;
    for (std::span<const ResolvedEdge> rest(candidates); !rest.empty();) {
        std::size_t n = 1;
        while (n < rest.size() && n < max_set && same_set(rest[n], rest.front())) {
            ++n;
        }
        from.push_back(rest.front().from_def);
        set.push_back(sets_.id(encode_set(rest.first(n))));
        rest = rest.subspan(n);
    }
    columns::put_column(body_, from);
    columns::put_column(body_, set);
}

std::uint32_t ResolutionEncoder::State::set_now(std::uint32_t old) {
    auto& now = set_now_.at(old);
    if (now == unnumbered) {
        ByteReader in(stored_->sets()[old], "RESOLVE candidate set");
        in.skip(1);
        in.skip_varints(1);
        ByteWriter set;
        set.copy(in.since(0));
        auto to_file = columns::get_column<std::uint64_t>(in);
        for (auto& file : to_file) {
            file = file_now(file);
        }
        columns::put_column(set, to_file);
        const auto to_def = in.at();
        skip_numbers(in);
        in.expect_done();
        set.copy(in.since(to_def));
        now = sets_.id(set.take());
    }
    return now;
}

void ResolutionEncoder::State::renumber(FileId file) {
    ByteReader in(stored_->body(file), "RESOLVE");
    const auto each = [&](const auto& now) {
        auto column = columns::get_column<std::uint32_t>(in);
        for (auto& number : column) {
            number = now(number);
        }
        columns::put_column(body_, column);
    };
    const auto copy = [&](const auto& skip) {
        const auto from = in.at();
        skip(in);
        body_.copy(in.since(from));
    };
    const auto imports = in.varcount(min_import);
    body_.varint(imports);
    for (std::uint32_t i = 0; i < imports; ++i) {
        each([&](std::uint32_t target) { return file_now(target); });
        body_.u8(in.u8());
        body_.varint(string_now(in.varint()));
        body_.varint(string_now(in.varint()));
    }
    copy(skip_numbers); // from
    each([&](std::uint32_t to) { return to == 0 ? 0 : file_now(to - 1) + 1; });
    copy(skip_numbers); // to_def
    copy(skip_bytes);   // tag
    copy(skip_numbers); // set_from
    each([&](std::uint32_t set) { return set_now(set); });
    auto consulted = columns::get_column<std::uint64_t>(in);
    for (auto& name : consulted) {
        name = string_now(name);
    }
    write_id_set(body_, std::move(consulted));
    each([&](std::uint32_t stem) { return static_cast<std::uint32_t>(string_now(stem)); });
    copy([](ByteReader& counts) { counts.skip_varints(3); });
    in.expect_done();
}

ResolutionEncoder::ResolutionEncoder() : state_(std::make_unique<State>()) {}

ResolutionEncoder::ResolutionEncoder(std::shared_ptr<const StoredResolutions> stored,
                                     std::vector<FileId> moved)
    : state_(std::make_unique<State>(std::move(stored), std::move(moved))) {}

ResolutionEncoder::~ResolutionEncoder() = default;

void ResolutionEncoder::add(const analysis::resolve::FileResolution& resolution) {
    state_->add(resolution);
}

void ResolutionEncoder::keep(FileId file) {
    state_->keep(file);
}

std::string ResolutionEncoder::finish() {
    return state_->finish();
}

std::string encode_resolutions(std::span<const analysis::resolve::FileResolution> resolutions) {
    ResolutionEncoder encoder;
    for (const auto& p : resolutions) {
        encoder.add(p);
    }
    return encoder.finish();
}

} // namespace ulsp::cache
