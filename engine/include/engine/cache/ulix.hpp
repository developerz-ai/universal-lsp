// `ulix`: the engine cache's container file. The same principles as
// graph-lite's on-disk format — a fixed header, a section table, every
// section 8-byte aligned and XXH3-checksummed, verified eagerly before any
// byte is trusted — but separate code: graph-lite knows nothing of this
// consumer, and this file knows nothing of graph-lite's layout.
//
//   header   64 B   magic "ULIX\0\r\n\x1a", u32 format, u32 sections,
//                   u64 file size, u64 table xxh3, u64 header xxh3 (of bytes 0..32)
//   table    32 B per section: u32 id, u32 0, u64 offset, u64 length, u64 xxh3
//   payloads 8-byte aligned, in table order
//
// Not a contract (ADR 0014): a format change bumps `ulix_format` and old
// caches are rebuilt, never migrated.
#ifndef ULSP_ENGINE_CACHE_ULIX_HPP
#define ULSP_ENGINE_CACHE_ULIX_HPP

#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::cache {

/// 41: C# nominal type identity columns in extracted facts.
/// 40: index.ulix has TRUSTED_REFS: which certain uses of a member rest on no unknown object being
///     written so, which a rename asks about. Refs::mixin tells how many types a call of C# or
///     Kotlin writes, whether a base of TypeScript is a value and what a read is checked against;
///     defs.parameters what a Swift function's labels and a C# `partial` type's own are.
/// 39: no layout change. Rebuild the checkpoint rather than reuse Kotlin expect ties or PHP
///     trait override prefixes that were stored as certain.
/// 38: index.ulix has PROVEN_REFS: which references of a name in a function are proven, where not
///     all of them are.
/// 37: a FACTS entry's summary says of which package the file is, and whether it has anything that
///     no name of it leads to; a row's flags that it is an extension (symbol_flags::extension).
/// 36: a FACTS entry has where the comments and strings of its file are
///     (analysis/extract/prose.hpp), after the docs, and modifier::narrowed, one more bit behind
///     the last. FileFacts::macro_blocks has an empty span for a macro called among a module's
///     items.
/// 35: FACTS entries have modifier::implicit, one more bit behind the last.
/// 34: FACTS entries have the calls of a Rust macro that are given items (FileFacts::given),
///     modifier::given, and one more bit of imports.conditional; FILES has the change time of
///     each file (workspace::FileStat::change_ns). modifier::partial and modifier::getter,
///     which move every bit behind them: 18 bits, in a column that holds 32. A number is stored in
///     as many bytes as it needs, so the width costs none. arity.bare, which was the upper
///     half of cpp.arity.parameters: the arity columns stand before the C++ ones, and Java,
///     Kotlin, C# and Scala have the first five.
///     A FACTS entry's summary says whether the file sets where constants are autoloaded from,
///     and whether a framework hands on what a function of it gives; a row's flags that no other
///     file has a name for it (symbol_flags::confined).
/// 33: that summary also says whether something stands there that only its name calls a test
///     (TestKind::named, one more kind in FACTS entries).
/// 32: a FACTS entry's summary says whether a test stands in the file.
/// 31: a FACTS entry has the docs of its definitions beside their words; of a definition's
///     hashes only those that say more than the others; VIEW says neither the docs nor what
///     follows from its other columns: a row's node id and its place in the file, the file of
///     a node that is a row. A node's id is 4 bytes.
/// 30: a FACTS entry has the words of its file's code (analysis/extract/code_words.hpp)
///     before the facts.
/// 29: SEARCH says of each term how many doc comments have it, and how many there are.
/// 28: the first digits of every symbol's handle, a column of VIEW
///     (engine/index/handles.hpp). Where a file's snippets are, and
///     the language of each, in FACTS entries.
/// 27: cpp.macro_makes, cpp.handed and cpp.given in FACTS entries: which macros make
///     another name of what they are given, and which names are given to one.
///     MacroForm::unread. The kinds of a definition are renumbered and more (ADR
///     0025): FACTS entries and VIEW store them as numbers. modifier::typedef_.
/// 26: SEARCH begins with the rows and the live rows of the table it was saved for,
///     which may be an earlier version of the one in VIEW.
/// 25: candidate edges in sets, each stored once, in VIEW (engine/index/candidate_sets.hpp:
///     a packed edge record has no candidate count, three sections hold the sets) and in
///     RESOLVE.
/// 24: cpp.macro_form and cpp.macro_def in FACTS entries: what each `#define` and
///     `#undef` does, and which definition it is. C files have the C++ columns.
/// 23: no layout change. .csproj, Directory.Build.props and .targets are resolver
///     config (C# compilation projects); a cache written before holds them as
///     files of no language that a warm start never reads again.
/// 22: a FACTS entry's digests carry each definition's shape (the body hash
///     without its own name, engine/index/def_shape.hpp) after its signature
///     hash: what pairs a rename in `changes_since`. defs.receiver (an
///     extension's receiver) and imports.project_wide (a C# `global using`).
///     Visibility::package renumbers `file` and `global`; modifier::handed.
/// 21: cpp.hidden.type in FACTS entries (the types of C++ fields),
///     imports.conditional (a Rust `use` under `#[cfg]`), imports.restriction
///     (the module of a Rust `pub(super) use`), imports.bound_visible (a
///     Python name declared `global` or `nonlocal`) and refs.mixin (a Ruby
///     `extend M` of the class around), and routes (which
///     function serves one).
/// 20: cpp.arity.shape and cpp.angled in FACTS entries, the `defines` edge kind.
/// 0.4.0 wrote that layout as 19. Guard: engine_cache_test
/// CacheLayout.ChangesOnlyWithItsFormatNumber.
/// 19: index.ulix's FILES, RECORDS and KEYWORD_TARGETS are cold blocks
/// (engine/cache/cold_block.hpp), as FACTS entries, SEARCH and RESOLVE were;
/// VIEW has no body and signature hash columns (a FACTS entry's digests hold
/// them).
/// 18: the C++ scope columns of FACTS entries, plus the namespace alias columns
/// that #223 added without a bump. A format 16 or 17 cache may therefore hold
/// either layout; nothing but this number tells them apart.
inline constexpr std::uint32_t ulix_format = 41;

/// Called before each step of an atomic write with the step's name; a test
/// throws from it to simulate a crash at that point.
using FaultHook = std::function<void(std::string_view step)>;

class UlixWriter {
public:
    void add(std::uint32_t id, std::string payload);

    /// The whole file, in memory.
    std::string bytes() const;

private:
    std::vector<std::pair<std::uint32_t, std::string>> sections_;
};

/// Tells one ulix file from any other: of its header, which covers every section's
/// checksum. `bytes` is a whole file, as UlixWriter makes it.
core::Hash128 ulix_fingerprint(std::string_view bytes);

class UlixFile {
public:
    /// Maps and verifies the whole file. Throws `CacheRejected` for anything
    /// wrong: magic, format, size, any checksum, an overlapping section.
    static UlixFile open(const std::filesystem::path& path);

    /// The payload of section `id`; nullopt when absent.
    std::optional<std::string_view> section(std::uint32_t id) const;

    /// A required section; `CacheRejected` when absent.
    std::string_view require(std::uint32_t id, std::string_view name) const;

    core::Hash128 fingerprint() const { return ulix_fingerprint(file_.view()); }

    std::size_t size() const noexcept { return file_.view().size(); }

private:
    explicit UlixFile(core::MappedFile file) : file_(std::move(file)) {}

    core::MappedFile file_;

    struct Entry {
        std::uint32_t id = 0;
        std::size_t offset = 0;
        std::size_t length = 0;
    };

    std::vector<Entry> sections_;
};

/// A file written in pieces and published atomically: the pieces go to a
/// sibling temp file; `commit` fsyncs it, renames it over `path` and fsyncs the
/// directory. Destroyed uncommitted (a throw, a simulated crash), the temp file
/// is removed and `path` is untouched. Throws `IoError` naming the failing call.
class AtomicWriter {
public:
    explicit AtomicWriter(std::filesystem::path path);
    ~AtomicWriter();
    AtomicWriter(const AtomicWriter&) = delete;
    AtomicWriter& operator=(const AtomicWriter&) = delete;
    AtomicWriter(AtomicWriter&&) = delete;
    AtomicWriter& operator=(AtomicWriter&&) = delete;

    void write(std::string_view bytes);

    /// Bytes written so far.
    std::uint64_t size() const noexcept { return size_; }

    /// `fault("fsync")` and `fault("rename")` are called before those steps.
    void commit(const FaultHook& fault = {});

private:
    [[noreturn]] void fail(const std::string& call) const;

    std::filesystem::path path_;
    std::filesystem::path tmp_;
    std::uint64_t size_ = 0;
    bool committed_ = false;
#if !defined(_WIN32)
    int fd_ = -1;
#else
    std::FILE* file_ = nullptr;
#endif
};

/// Writes `bytes` to `path` atomically: a sibling temp file, fsync, rename,
/// fsync of the directory. A crash at any step leaves the old `path` intact.
/// Throws `IoError` naming the path and the failing call.
void write_atomic(const std::filesystem::path& path, std::string_view bytes,
                  const FaultHook& fault = {});

} // namespace ulsp::cache

#endif // ULSP_ENGINE_CACHE_ULIX_HPP
