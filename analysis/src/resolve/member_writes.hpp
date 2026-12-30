// Who writes a member that no declaration types. `self.api = Api()` says what `self.api` is
// for as long as no other code gives the object another one, and any file may
// (`box.api = Fake()`). A type that rests on such members comes with their names
// (extract::kHeld); this says whether another file, or another class, may write one.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_MEMBER_WRITES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_MEMBER_WRITES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "analysis/support/strings.hpp"
#include "short_list.hpp"

#include <compare>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace ulsp::analysis::resolve {

struct FileRecord;
struct Workspace;

/// Lua's table of the global names, which types/rebinds.cpp says one is a member of.
constexpr std::string_view kLuaGlobals = "_G";

/// `api` of `x.api = ...`, and the class whose instance `x` is, by its own name.
struct MemberWrite {
    /// The file does not tell what the object is.
    static constexpr Sid any = std::numeric_limits<Sid>::max();
    /// Python: nor of what class it is for sure, but it is no module, whose variables are its
    /// members. What a method gives its object is not taken for changed by such a write
    /// (docs/analysis/README.md, "What an object is given").
    static constexpr Sid object = any - 1;
    /// Python: a class that nobody names, which may be any: `type(x).api = ...`, `cls.api = ...` of
    /// a parameter `cls`.
    static constexpr Sid some_class = any - 2;
    static constexpr Sid kModule = Sid{1} << 31U;

    Sid member = 0;
    Sid on = any;

    /// Python: the module called `name`, by its own name.
    static constexpr Sid of_module(Sid name) { return name | kModule; }

    /// `whose` is the name of a class.
    static constexpr bool of_class(Sid whose) { return whose < kModule; }

    friend auto operator<=>(const MemberWrite&, const MemberWrite&) = default;
};

/// `class Sub(Base)`, both by their own names, whatever an import calls them.
struct ClassBase {
    Sid klass = 0;
    Sid base = 0;

    friend auto operator<=>(const ClassBase&, const ClassBase&) = default;
};

/// Row `r` of the references writes a member by its name. Kept in a surface.
bool writes_member(const extract::FileFacts& facts, std::uint32_t r);

/// Whether any file of its language may write a member of another's class, and no declaration
/// says so: member_writes() and class_bases() are of these alone.
bool writes_from_anywhere(std::string_view language);

/// The language the file's code writes members in, interned: a page's script is JavaScript.
Sid speech_of(StringPool& strings, const FileRecord& record);

/// Both sorted, each once; empty for a language whose types declare their members.
std::vector<MemberWrite> member_writes(StringPool& strings, const FileRecord& record);
std::vector<ClassBase> class_bases(StringPool& strings, const FileRecord& record);

class MemberWrites {
public:
    /// The rows of one name stay where they are while other names get theirs: who writes a
    /// member is asked, row by row, about classes that have writers and bases of their own.
    template <class Row>
    using Table = ankerl::unordered_dense::segmented_map<Sid, ShortList<Row>>;

    struct Writer {
        FileId file;
        Sid on; // MemberWrite::on
    };

    struct Kin {
        FileId file;
        Sid name;
    };

    void add(FileId file, const FileRecord& record);
    void remove(FileId file, const FileRecord& record);

    std::span<const Writer> writers(Sid member) const;
    /// What is written as a base of the classes called `klass`, and under those called `base`.
    std::span<const Kin> bases(Sid klass) const;
    std::span<const Kin> heirs(Sid base) const;

private:
    Table<Writer> writers_;
    Table<Kin> bases_;
    Table<Kin> heirs_;
};

/// Who gives a member something else than the code that its type was compared with.
enum class WrittenBy : std::uint8_t {
    nobody,
    /// Python: who does so on an object of no known class (MemberWrite::object). Taken for nobody,
    /// and noted (Workspace::on_trust).
    stranger,
    another,
};

/// Per file, member asked about and the class that it is read of, for one batch: the answer and the
/// names it depends on.
struct WrittenAnswer {
    WrittenBy by = WrittenBy::nobody;
    std::vector<Sid> asked;
};

using WrittenAnswers = std::map<std::tuple<FileId, std::string, Sid>, WrittenAnswer>;

/// Of whom a member is read, where that is another class than the one that declares it: `Low` of
/// `low.api` and `Box`. What is written on an object that is no Low says nothing then.
struct ReadOf {
    Sid declares = 0;
    Sid reads = 0; // the class below
};

/// Whether code that the types of `home` were not compared with may write one of `members`
/// (extract::Held::members, of a type in `home`): a type that rests on it is not proven.
/// `consulted` gains every name the answer depends on.
bool written_elsewhere(Workspace& ws, FileId home, std::string_view members,
                       FlatSet<Sid>& consulted, std::optional<ReadOf> of = std::nullopt);

/// The same, where the string of `home` at `offset` is what has the members: each value of a type
/// asks again.
bool written_by_others(Workspace& ws, FileId home, std::uint32_t offset, std::string_view members,
                       FlatSet<Sid>& consulted);

/// Two files but `except` give a member `name` to what may be anything (MemberWrite::any): then
/// written_elsewhere() says so of it in every file.
bool written_by_two(Workspace& ws, Sid name, FileId except);

/// Whether what a class called `klass` of `file` is built on may be any class
/// (`Alias = Box; class Sub(Alias)`): each member is then as good as written elsewhere.
bool kin_in_doubt(Workspace& ws, FileId file, Sid klass);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_MEMBER_WRITES_HPP
