// Where the workspace's code spells a symbol's name and nothing the index
// proved says what it means there.
//
// Edges record the uses extraction reads and resolution can bind. A use a
// language's rules do not record, or the resolver could not bind, leaves no
// edge: "0 callers" and "every site renamed" are then claims about the index,
// not about the code. This reads the text itself, so it stays true whatever a
// plugin records: every whole-word occurrence of the name that is not
//   - a reference of the symbol the index lists (certain or guessed: its own
//     answer has it), or its definition,
//   - another definition of the name, or a reference proven to mean one,
//   - in a comment or a string, a local variable, a name from outside the
//     workspace, or a place the language cannot mean the symbol by
// is an unexplained use. In a page, a string and an attribute may use a name of another
// language, and are read for it (index/name_pages.hpp). Those of a type that its constructors, its
// destructor and its members outside it spell are listed apart (NameUses::along). What tells them
// apart: name_syntax.hpp (the syntax), FileFacts (definitions, imports), the graph (what a scope
// reaches).
//
// `rename` (MCP, LSP), `edit_symbol`, and every answer that reports a zero
// read this one scan. What a file's code has as words is indexed with its facts
// (analysis/extract/code_words.hpp): an answer opens the files that may have the name, once
// the index is what is on disk. What writes reads every file. A text search is the next
// filter: only a file that has the word is decoded, and only one with an occurrence the
// facts leave open is parsed.
#ifndef ULSP_ENGINE_INDEX_NAME_USES_HPP
#define ULSP_ENGINE_INDEX_NAME_USES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/reference_sites.hpp"
#include "engine/index/unread_files.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

class DiskLooks;
class ScanProgress;

struct NameUse {
    std::uint32_t file = 0; // index into IndexSnapshot::files()
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::uint32_t line = 0; // 0-based
    /// The line, trimmed and cut at 160 bytes.
    std::string code;

    friend bool operator==(const NameUse&, const NameUse&) = default;
};

/// Why NameUses::only_beside_unknown(), of both ways to it.
inline constexpr std::string_view beside_unknown =
    "what it may run instead of was not worked out: of the classes that a subclass joins to its "
    "own "
    "one has the name more than once, or they are too many to go through";

struct NameUses {
    /// By path, then offset; at most NameScan::limit. The name stands there, but for an attribute
    /// written without the end of it: C#'s `[Audit]` of an `AuditAttribute`.
    std::vector<NameUse> unexplained;
    /// Where another definition has the name of the type asked about: its constructors
    /// (`Gate(int n)`), its destructor, what makes one by its constructor's edge, and the
    /// type before a member that stands outside it (`int Gate::run() {}`). And the other
    /// definitions of the symbol in its own scope (engine/index/symbol_parts.hpp), with what
    /// uses it by their edge. No use of the one asked about, and wrong the moment that one
    /// alone is renamed. Of several asked about that are one symbol, the first has them. By
    /// path, then offset.
    std::vector<NameUse> along;
    /// The definitions that may be the symbol's too, most in another file: a Ruby class
    /// opened again, a C# partial class, a C++ namespace. And what uses it by their edge.
    /// By path, then offset; only where NameScan::again asks.
    std::vector<NameUse> again;
    /// The statements that import it by another name, which the text around it cannot show:
    /// `import make from './store'` of an `export default function createStore`. A use by
    /// all signs, and no place the name is written. By path, then offset; at most
    /// NameScan::limit.
    std::vector<NameUse> aliases;
    /// Where code of another language of its family may use it by the name it has there, and no
    /// edge says so (index/accessor_uses.hpp): Java's `UtilKt.other()` of a Kotlin
    /// `@JvmName("other") fun run()`, and an accessor that too much is called like for a guess.
    /// By path, then offset; at most NameScan::limit.
    std::vector<NameUse> elsewhere;
    /// The import statements proven to take it by its name where no edge says so, for their file
    /// does no more with it: `export { open } from './a'`, `from .a import open` of a package's
    /// __init__.py, and the name in its `__all__`. Uses, and a rename writes them. By path, then
    /// offset; all of them. Where NameScan::again asks also `title` of Rust's `title::text()`.
    std::vector<NameUse> taken;
    /// Members of a value that is taken not to have the symbol, for its type is another one's or
    /// for a function is no member, where nothing proves it: `door.open()` of a `Door` that has no
    /// `open`. One behind `if (door is Till)` is unexplained instead (index/name_checked.hpp). By
    /// path, then offset; only where NameScan::again asks, which leaves them and has to say so.
    std::vector<NameUse> presumed;
    /// Strings that spell the name (`"app.tasks.run"`), which a framework may
    /// look it up by. No use by themselves; at most NameScan::limit.
    std::vector<NameUse> quoted;
    /// The files that may use the name and that nobody judged, by path: a bundle that writes it and
    /// was not parsed, and source over the size limit, which is in no index. `rename` leaves them.
    std::vector<UnreadFile> passed_over;
    /// What cannot be read and may use it (IndexStatus::unreadable): every directory, and the
    /// files of its languages; none for a name that only its own file sees. It stops what writes.
    /// Of every name the same is true, so an answer says it once (render::freshness), and no name
    /// is unused for that.
    std::vector<UnreadFile> unreadable;
    /// The methods it overrides (overridden_by, callers.hpp), as dense nodes, and how many
    /// definitions and files use those: each may run this one, and none says so.
    std::vector<std::uint32_t> overridden;
    /// How many of those, the last ones, it overrides by nothing but what its class has, where the
    /// language takes that for the type (index/shapes.hpp).
    std::size_t by_shape = 0;
    std::size_t through = 0;
    /// How many of `through` the answer has among its guesses (drop_guessed).
    std::size_t through_guessed = 0;
    /// The files not read, or not to their end: 0 when `complete`.
    std::size_t unread = 0;
    /// The languages of the files it was looked for in, by name; empty when those are all that
    /// are indexed. Nothing is said of a use in another's (a class that JSON names).
    std::vector<std::string> languages;
    /// The limit was reached and the scan of this name stopped: there may be more.
    bool more = false;
    /// Some of `elsewhere` are an accessor's, which has another name once this has.
    bool accessors = false;
    /// Of what is told of the name, some is among the answer's guesses (drop_guessed).
    bool guessed = false;
    /// It is said to override one, and none is here: a library's, which calls it.
    bool overrides_unseen = false;
    /// Code runs it without its name (modifier::implicit): `a == b`, the end of a scope. No use
    /// of that kind is looked for.
    bool implicit = false;
    /// No file was left unread and the relationship walk finished. False for a deadline,
    /// an exhausted NameScan::most_parsed budget, or an incomplete relationship walk.
    /// In a file whose extraction failed, or whose places took too long to judge,
    /// every place is unexplained.
    bool complete = true;
    /// All of `unread` were left for NameScan::most_parsed: a scan without it reads them.
    bool left = false;
    /// The beside-override search was incomplete, including unresolved ambiguity. It does not
    /// mean a file was skipped.
    bool relationship_limited = false;

    /// Whether that is all that is missing: each file was read, and the next scan finds no more.
    bool only_beside_unknown() const noexcept {
        return relationship_limited && unread == 0 && !more;
    }

    /// Nothing in the code spells it that is not known to mean it or something else. Not where
    /// the limit ended the scan: of what it found some may be told as something else since
    /// (drop_guessed), and what comes after it was never judged.
    bool unnamed() const noexcept {
        return unexplained.empty() && aliases.empty() && elsewhere.empty() && !more;
    }

    /// Nor may a file use it that was not read, does one take it that no edge tells of, or may
    /// anything run it through a method it overrides, that no guess tells of, or without its name:
    /// an answer has nothing to say of this name that it does not say of every one.
    bool nothing_told() const noexcept {
        return unnamed() && passed_over.empty() && taken.empty() && through == through_guessed &&
               !overrides_unseen && !implicit;
    }

    /// Nor may what cannot be read use it: as far as it was looked for (`complete`) it is unused.
    bool none() const noexcept { return nothing_told() && unreadable.empty(); }
};

/// Whether code runs the definition `row` without its name (NameUses::implicit), which is the
/// language's to choose: `operator==`, `~Till`, Python's `__eq__`.
bool runs_unnamed(const IndexSnapshot& snap, analysis::index::Row row);

struct NameScan {
    std::filesystem::path root;
    std::size_t limit = 50;
    /// A string that spells the name counts towards `limit` as a use does: who asks only whether
    /// there is any looks no further.
    bool strings_count = false;
    /// How many threads judge the files, whoever asks among them. With more than one, `expired`,
    /// `buffer`, `buffer_facts` and `settled` are called from each of them. One where `most_parsed`
    /// is a limit.
    std::size_t threads = 1;
    /// Polled per file and per place; true stops the scan. Null never stops it.
    std::function<bool()> expired{};
    std::stop_token stop{};
    /// What a file holds instead of what is on disk (an editor's buffer);
    /// nullopt: the disk. Null: always the disk.
    std::function<std::optional<std::string>(std::string_view path)> buffer{};
    /// What that buffer declares and imports, while it holds the text with the hash `content`.
    /// Null, or an answer that is: nobody knows where the functions of such a text are.
    std::function<std::shared_ptr<const analysis::extract::FileFacts>(std::string_view path,
                                                                      const core::Hash128& content)>
        buffer_facts{};
    /// A file is not opened when none of the code indexed of it has the name and a stat shows
    /// it is still that code (index/known_words.hpp). False reads them all, for what is
    /// written on the strength of the answer.
    bool indexed_words = false;
    /// An import of the name into a file where a certain edge says the symbol is used is none
    /// unexplained: that use tells of it, and the file need not be parsed for it. But for an
    /// `alias` of Elixir, which binds the name that the use writes. False where each place is
    /// written.
    bool imports_told = false;
    /// Who asks renames an Elixir module and has module_spellings() (index/module_spellings.hpp),
    /// which says of each place that names one by less than its whole name what is to stand there:
    /// it is not looked for by a part of the name.
    bool modules_told = false;
    /// Who asks finds C#'s `[Audit]` of an `AuditAttribute` by itself in the `buffer`s that have
    /// another text than was indexed (lsp/rename_short.hpp). Else the scan is not `complete` with
    /// one.
    bool short_told = false;
    /// How many bytes of files are parsed to tell what a place means, where the index does
    /// not. A file past it is left (NameUses::left), and smaller ones after it still read.
    /// For an answer that is about more than the zero. A file whose places are known (ReadPlaces)
    /// costs nothing of it, so the same question asked again reads what was left: a share of a
    /// deadline would make that a matter of the machine.
    std::size_t most_parsed = std::numeric_limits<std::size_t>::max();
    /// NameUses::again and `presumed` are wanted, and all of both whatever `limit`: a write leaves
    /// or changes them, and half of it breaks the code. A module opened in thousands of files has
    /// as many for each of its definitions asked about, so who does not read it does not ask.
    bool again = false;
    /// The symbols are renamed together, and with them whatever may mean one of them. A place that
    /// is unexplained for one is not judged for those after it, and no list has it for two: of the
    /// 2,600 `new` of a repository each line would be kept as often for every one of its places.
    bool as_one = false;
    /// True for a place that whoever asks learns nothing from: it is not judged, for any of the
    /// symbols of its name. Null: each is.
    std::function<bool(std::uint32_t file, std::uint32_t begin)> settled{};
    /// The files the answer is about, ascending: no other is read, counted as `unread`, or gone
    /// through. None given: all.
    std::optional<std::span<const std::uint32_t>> only{};
    /// What earlier scans judged, and where this one adds what it does (scan_progress.hpp), but
    /// for a scan with `most_parsed`, `settled` or `only`. Null: nobody asks again.
    ScanProgress* progress = nullptr;
    /// Told of each file the scan comes to: which one of how many. Null: nobody watches.
    std::function<void(std::size_t file, std::size_t files)> reading{};
    /// What the scans of one answer know of the disk (disk_looks.hpp), where `indexed_words` asks
    /// it. Null: this one asks for itself.
    DiskLooks* looks = nullptr;
};

/// The unexplained uses of the symbols `nodes` (dense; a C/C++ function's
/// declarations are one symbol), one entry each, from one pass over the files.
/// A file node has none.
std::vector<NameUses> unexplained_uses(const IndexSnapshot& snap,
                                       std::span<const std::uint32_t> nodes, const NameScan& scan);

NameUses unexplained_uses(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan);

/// An edge speaks for a scope, a function or a file's top level, not for a line:
/// beside `io.load(f)`, `json.load(f)` in one function is listed for `load` as well.
/// This is what the text says a listed reference means.
enum class SiteMeaning : std::uint8_t {
    listed,  // what the index says of it
    other,   // it cannot be the symbol
    open,    // it may be
    subject, // it can be nothing else
    unread,  // not looked at: its file is past NameScan::most_parsed
};

/// A listed reference: where the name starts in what the file holds now, and whether
/// its edge is certain.
struct SitePlace {
    std::uint32_t file = 0;
    std::uint32_t begin = 0;
    bool certain = true;
};

/// One per place, in their order; files are read as unexplained_uses reads them.
std::vector<SiteMeaning> site_meanings(const IndexSnapshot& snap, std::uint32_t node,
                                       std::span<const SitePlace> places, const NameScan& scan);

/// The listed references of one symbol.
struct SymbolPlaces {
    std::uint32_t node = 0;
    std::span<const SitePlace> places;
};

/// The same of each of `asked`: a file with places of several is read once.
std::vector<std::vector<SiteMeaning>>
site_meanings(const IndexSnapshot& snap, std::span<const SymbolPlaces> asked, const NameScan& scan);

/// reference_sites with each meaning applied: what cannot be the symbol left out,
/// `certain` where the resolver or the text proves it. Only files with a site in doubt
/// are read, and one changed since it was indexed keeps what the index says.
/// `guesses` false leaves the sites of uncertain edges as they are, for an answer that lists them
/// as such: a method called `filter` has thousands, each a file to parse.
std::vector<ReferenceSite> settled_sites(const IndexSnapshot& snap, std::uint32_t node,
                                         const NameScan& scan, bool guesses = true);
/// The same of each of `nodes`: a file with places of several is read once, and
/// NameScan::most_parsed is for all of them. A place in a file past it is `unread`.
/// `together`: what reference_sites has for each of them. None given: it alone.
std::vector<std::vector<ReferenceSite>>
settled_sites(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes, const NameScan& scan,
              bool guesses = true, std::span<const std::span<const std::uint32_t>> together = {});

/// What a rename writes in place of a name.
struct RenamedSpelling {
    std::string text;
    /// Where the old name goes as well, `run = `: in front of what C#'s `new { till.run }` reads,
    /// whose member is called by that.
    std::optional<std::uint32_t> kept{};
};

/// What renaming the symbol to `new_name` writes at each place: the name, or a pair where
/// one word is a key and a value. `{ run }` keeps its key, `{ run: start }`; a member's
/// becomes `{ start: run }`.
std::vector<RenamedSpelling> renamed_spellings(const IndexSnapshot& snap, std::uint32_t node,
                                               std::span<const SitePlace> places,
                                               const std::string& new_name, const NameScan& scan);

/// Whether any module may give the symbol another name: none gives a method one.
bool may_have_another_name(const IndexSnapshot& snap, std::uint32_t node);

/// Which of `sites`, places of the symbol, write another name of it that is spelled like its own:
/// `open()` behind a module that says `export { inner as open }`. Each is a use, and stays as it is
/// when the symbol is renamed, for the module goes on calling it so.
/// None of any where the symbol has none (may_have_another_name()).
std::vector<bool> by_another_name(const IndexSnapshot& snap, std::uint32_t node,
                                  std::span<const ReferenceSite> sites, const NameScan& scan);

/// From here on a symbol is the dense nodes of its definitions: one, or each place of a
/// container that several files open (places_of, queries.hpp).
using SymbolNodes = std::span<const std::uint32_t>;

/// The certain edges into a symbol, but its own (recursion).
struct ProvenUses {
    std::size_t calls = 0;
    /// Reads, writes, types, bases ...: every other dependency.
    std::size_t others = 0;

    bool none() const noexcept { return calls + others == 0; }
};

ProvenUses proven_uses(const IndexSnapshot& snap, SymbolNodes symbol);
ProvenUses proven_uses(const IndexSnapshot& snap, std::uint32_t node);

/// Whether `e` guesses that something uses a symbol and does not call it: `on(x.fetch)`. A test
/// named after what it tests (`tests`) is none: its call or its read has an edge of its own.
bool guesses_other_use(const QueryEdge& e) noexcept;

/// What may use a symbol that no certain call reaches: its uncertain edges, the likeliest first
/// (of the fewest candidates, then code before tests), then by place. The calls alone where
/// something else is certain. Empty where a certain call reaches it.
std::vector<QueryEdge> guessed_uses(const IndexSnapshot& snap, SymbolNodes symbol);
std::vector<QueryEdge> guessed_uses(const IndexSnapshot& snap, std::uint32_t node);

/// The unexplained uses of each symbol of `nodes` that a zero would be claimed
/// of: no certain call reaches it (`calls_only`), or no certain dependency. A container of which
/// several places are among them is one symbol, and used where any of these is.
struct Unproven {
    std::uint32_t node = 0; // the first of its symbol
    NameUses uses;
    /// guessed_uses(): a zero beside them is shown with them, never with their number
    /// alone (ADR 0010).
    std::vector<QueryEdge> guesses{};
};

std::vector<Unproven> unproven_zeroes(const IndexSnapshot& snap,
                                      std::span<const std::uint32_t> nodes, bool calls_only,
                                      const NameScan& scan);

/// Leaves out of a symbol's `uses` each place of a guess that the answer lists or counts, so that
/// none is told twice, and says so (NameUses::guessed, through_guessed). Of a guess it does not
/// tell the place stays. And the definition of what it overrides, where that is told with who
/// uses it. For an answer alone: who writes on the strength of it asks
/// unexplained_uses.
void drop_guessed(const IndexSnapshot& snap, SymbolNodes symbol, NameUses& uses);
void drop_guessed(const IndexSnapshot& snap, std::uint32_t node, NameUses& uses);

/// Leaves out of a symbol's NameUses::aliases what is no other name: `import createStore from
/// './store'` gives what is exported as `default` the name it has, and where an edge comes from
/// that file the import is what it goes by. One beside it, by another name, stays.
void drop_explained(const IndexSnapshot& snap, SymbolNodes symbol, std::vector<NameUse>& aliases);
void drop_explained(const IndexSnapshot& snap, std::uint32_t node, std::vector<NameUse>& aliases);

/// `nodes`, those of one symbol together, in the order of the first of each: the places of a
/// container that several files open are one symbol. A file is by itself.
std::vector<std::vector<std::uint32_t>> by_symbol(const IndexSnapshot& snap,
                                                  std::span<const std::uint32_t> nodes);

/// How many symbols `nodes` are (by_symbol); a file is none, and has no name to look for.
std::size_t symbols_among(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes);

/// NameScan::most_parsed of an answer that is about more than who uses a name. A word used
/// everywhere stands in megabytes of files where only the syntax tells what it means: past
/// this the answer says what is not known, and `relations` reads that.
inline constexpr std::size_t beside_parses = std::size_t{64} << 10;

/// The same of the symbols a query names, whose uses `explore` lists and calls whole.
inline constexpr std::size_t named_parses = std::size_t{1} << 20;

/// Those zeroes, and each other symbol of `nodes` that the code may use where no edge says so,
/// or whose files were not all read: that one caller is proven says nothing of the others. For
/// these at most `proven_parses` are parsed. In the order of `nodes`.
std::vector<Unproven> open_uses(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                                bool calls_only, const NameScan& scan, std::size_t proven_parses);

/// The same of one container and all its places: a single entry, or none.
std::vector<Unproven> open_uses_of_one(const IndexSnapshot& snap, SymbolNodes symbol,
                                       bool calls_only, const NameScan& scan,
                                       std::size_t proven_parses);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_NAME_USES_HPP
