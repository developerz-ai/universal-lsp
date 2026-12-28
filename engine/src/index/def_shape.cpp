#include "engine/index/def_shape.hpp"

#include "engine/index/file_record.hpp"

#include <xxhash.h>

#include <algorithm>
#include <limits>
#include <utility>
#include <vector>

namespace ulsp::indexer {
namespace {

constexpr char marker = '\x01';
constexpr std::string_view replacement(&marker, 1);

bool identifier_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' ||
           u == '$' || u >= 0x80;
}

bool space_byte(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

/// The receivers through which a definition names itself: `self.m`,
/// `this->m`, `Self::m`, PHP `$this->m` / `static::m`, Python `cls.m`.
bool own_receiver(std::string_view word) noexcept {
    return word == "self" || word == "this" || word == "Self" || word == "cls" ||
           word == "static" || word == "$this";
}

constexpr std::size_t none = std::string_view::npos;

/// Where the member-access operator right before `at` starts (`.`, `?.`,
/// `->`, `::`, spaces around it allowed; Lua's `obj:m` only written tight);
/// `none` when there is none.
std::size_t access_before(std::string_view text, std::size_t at) noexcept {
    if (at >= 2 && text[at - 1] == ':' && text[at - 2] != ':' && identifier_byte(text[at - 2])) {
        return at - 1; // a spaced `:` is a ternary's, a label's or a keyword argument's
    }
    std::size_t i = at;
    while (i > 0 && space_byte(text[i - 1])) {
        --i;
    }
    if (i >= 2 && (text.substr(i - 2, 2) == "->" || text.substr(i - 2, 2) == "::")) {
        return i - 2;
    }
    if (i >= 1 && text[i - 1] == '.') {
        return i >= 2 && text[i - 2] == '?' ? i - 2 : i - 1;
    }
    return none;
}

/// Whether the name at `at` can be the definition itself: bare, or behind
/// exactly one access whose receiver is one of its own (`self.m`, `this->m`,
/// `Self::m`) and is not itself a member (`client.self.m`). Constant work per
/// occurrence. Everything else is kept: `client.m`, `C.m`, `::m`, `f().m`.
/// Keeping one the definition did mean is a missed rename pairing, never a
/// wrong one, and it is kept on both sides of a rename alike.
bool self_reference(std::string_view text, std::size_t at) noexcept {
    const std::size_t op = access_before(text, at);
    if (op == none) {
        return true;
    }
    std::size_t end = op;
    while (end > 0 && space_byte(text[end - 1])) {
        --end;
    }
    std::size_t begin = end;
    while (begin > 0 && identifier_byte(text[begin - 1])) {
        --begin;
    }
    return own_receiver(text.substr(begin, end - begin)) && access_before(text, begin) == none;
}

// Keep unchanged runs as views into the source. The same name and access rules
// drive the string helper and the fingerprint stream.
template <class Emit>
void without_own_name(std::string_view text, std::string_view name, const Emit& emit) {
    // A boundary is checked only on a side where the name itself is an
    // identifier byte: `empty?` ends a token whatever follows it. Name is nonempty.
    const bool open_start = identifier_byte(name.front());
    const bool open_end = identifier_byte(name.back());
    std::size_t copied = 0;
    std::size_t search = 0;
    for (auto at = text.find(name); at != none; at = text.find(name, search)) {
        const std::size_t end = at + name.size();
        search = at + 1;
        if ((open_start && at > 0 && identifier_byte(text[at - 1])) ||
            (open_end && end < text.size() && identifier_byte(text[end])) ||
            !self_reference(text, at)) {
            continue;
        }
        emit(text.substr(copied, at - copied));
        emit(replacement);
        copied = end;
        search = end;
    }
    emit(text.substr(copied));
}

template <bool measure>
class ShapeStream {
public:
    ShapeStream() { XXH3_64bits_reset(hash_); }

    ShapeStream(const ShapeStream&) = delete;
    ShapeStream& operator=(const ShapeStream&) = delete;
    ShapeStream(ShapeStream&&) = delete;
    ShapeStream& operator=(ShapeStream&&) = delete;
    ~ShapeStream() = default;

    void add(std::string_view bytes) {
        if (!bytes.empty()) {
            XXH3_64bits_update(hash_, bytes.data(), bytes.size());
            note(bytes.size());
        }
    }

    void normalized(std::string_view text, std::string_view name, bool body = false) {
        // Count the search input once, not as part of every emitted run.
        note(text.size());
        without_own_name(text, name, [&](std::string_view bytes) {
            if (body && significant_ < min_shape_bytes) {
                // Count only until eligibility is settled, not the whole body.
                std::size_t i = 0;
                for (; i < bytes.size() && significant_ < min_shape_bytes; ++i) {
                    if (!space_byte(bytes[i]) && bytes[i] != marker) {
                        ++significant_;
                    }
                }
                note(i);
            }
            add(bytes);
        });
    }

    std::uint64_t finish() const {
        if (significant_ < min_shape_bytes) {
            return 0;
        }
        const auto hash = XXH3_64bits_digest(hash_);
        return hash == 0 || hash == unread_shape ? 1 : hash;
    }

    std::size_t work_bytes() const { return work_bytes_; }

private:
    void note(std::size_t size) {
        if constexpr (measure) {
            work_bytes_ += size;
        }
    }

    // Indirect as in graph-lite's streaming hash to avoid a false-positive
    // short-input bounds diagnostic from clang's static analyzer.
    XXH3_state_t storage_;
    XXH3_state_t* const hash_ = &storage_;
    std::size_t significant_ = 0;
    std::size_t work_bytes_ = 0;
};

template <bool measure>
void write_shape(const analysis::extract::FileFacts& facts, std::uint32_t def,
                 std::string_view text, ShapeStream<measure>& out) {
    const std::string_view name = facts.str(facts.defs.name[def]);
    const analysis::extract::Span range = facts.defs.range[def].bytes;
    const analysis::extract::Span declared = facts.defs.name_range[def].bytes;
    if (name.empty() || range.begin >= range.end || range.end > text.size() ||
        declared.begin < range.begin || declared.end < declared.begin || declared.end > range.end) {
        return;
    }
    const std::string_view header = text.substr(range.begin, declared.begin - range.begin);
    // The declared name goes by its span: no self-reference spells its header's
    // qualifier. The signature ends at a token boundary, so no name is split by it.
    const analysis::extract::Span signature = facts.defs.signature[def];
    const std::uint32_t split = std::max(
        declared.end,
        signature.empty() ? range.begin : std::clamp(signature.end, range.begin, range.end));
    out.normalized(header, name);
    out.add(replacement);
    out.normalized(text.substr(declared.end, split - declared.end), name);
    out.normalized(text.substr(split, range.end - split), name, true);
}

} // namespace

std::string erase_own_name(std::string_view text, std::string_view name) {
    if (name.empty()) {
        return std::string(text);
    }
    std::string out;
    out.reserve(text.size());
    without_own_name(text, name, [&](std::string_view bytes) { out.append(bytes); });
    return out;
}

std::uint64_t def_shape(const analysis::extract::FileFacts& facts, std::uint32_t def,
                        std::string_view text) {
    ShapeStream<false> stream;
    write_shape(facts, def, text, stream);
    return stream.finish();
}

// Same path with work accounting enabled for deterministic regression tests.
std::pair<std::size_t, std::size_t> def_shape_work(const analysis::extract::FileFacts& facts,
                                                   std::uint32_t def, std::string_view text) {
    ShapeStream<true> stream;
    write_shape(facts, def, text, stream);
    return {stream.work_bytes(), sizeof(stream)};
}

void definition_shapes(const analysis::extract::FileFacts& facts, std::string_view text,
                       std::vector<DefDigest>& digests, std::size_t* work);

void definition_shapes(const analysis::extract::FileFacts& facts, std::string_view text,
                       std::vector<DefDigest>& digests, std::size_t* work) {
    // Precharge the full range for search, eligibility and hashing, including the
    // declaration marker. Keep the usual short inner definitions when large outer
    // spans would exhaust the budget. No partial fingerprint is ever published.
    constexpr std::size_t passes = 3;
    constexpr std::size_t budget = 8;
    // Limit the needle too: string_view::find can compare it at each offset.
    constexpr std::size_t max_name_bytes = 128;
    constexpr std::size_t max_input = std::numeric_limits<std::size_t>::max() / budget;
    std::size_t remaining = std::min(text.size(), max_input) * budget;
    for (std::size_t i = digests.size(); i > 0; --i) {
        const auto d = static_cast<std::uint32_t>(i - 1);
        const auto range = facts.defs.range[d].bytes;
        if (range.begin >= range.end || range.end > text.size()) {
            continue;
        }
        const auto bytes = range.end - range.begin;
        if (bytes >= remaining / passes || facts.defs.name[d].length > max_name_bytes) {
            digests[d].shape = unread_shape;
            continue;
        }
        remaining -= (static_cast<std::size_t>(bytes) + 1) * passes;
        if (work == nullptr) {
            digests[d].shape = def_shape(facts, d, text);
        } else {
            ShapeStream<true> stream;
            write_shape(facts, d, text, stream);
            digests[d].shape = stream.finish();
            *work += stream.work_bytes();
        }
    }
}

} // namespace ulsp::indexer
