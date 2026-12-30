// Kotlin's part of a lookup: what a bare name is called on where nothing says it. A lambda may
// run on an object of its own (`fun box(block: Box.() -> Unit)`), a function on its receiver, a
// class has its members: a name is asked of each, the innermost first, before the file's and the
// package's. And what one file sees of another at all.
//
// The blocks that may have an object of their own are facts of the file (NamespaceDirectives);
// whose it is, the function that is given the block says, in whatever file it is declared.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_KOTLIN_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_KOTLIN_LOOKUP_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

struct Call;
class Lookup;

/// Whether file `from` can name `ref` at all, of Kotlin: not what is private to another file, nor
/// what is only compiled for other platforms.
bool kotlin_sees(Workspace& ws, FileId from, SymRef ref);

/// Whether `ref` is `internal` in another module than that of `from`, by their paths. It is not
/// seen there, but that an import by name may say so all the same
/// (`@Suppress("INVISIBLE_MEMBER")`).
bool kept_in_module(Workspace& ws, FileId from, SymRef ref);

class KotlinLookup {
public:
    explicit KotlinLookup(Lookup& lookup);

    /// What bare `name` is of the objects the lambdas around it run on; none: of none. Where the
    /// type of one is not told it may be that one's, or what it is without them.
    Outcome of_lambdas(std::string_view name, extract::RefContext context, std::uint32_t enclosing);

    /// The extensions of `name` that a value may take whose type `hint` says, and whose class has
    /// no such member that is told here. None: no scope shows one.
    Outcome on_value(const TypeHint& hint, std::string_view name, extract::RefContext context,
                     std::uint32_t enclosing);

    /// The extensions of the companion of class `type`, `fun Url.Companion.of()`, that `Url.of()`
    /// means where the class has none of the name.
    Outcome on_companion(std::string_view type, std::string_view name, extract::RefContext context,
                         std::uint32_t enclosing);

    /// `o`, what reference `ref` means, without what its file cannot mean; a candidate where
    /// that is not sure. `call`: the arguments, where it is a call.
    void limit(Outcome& o, std::uint32_t ref, Call* call);

    /// Whether a bare call in `enclosing` of a function of that name can mean `function`: false for
    /// an extension of a type that nothing around is of, `fun String.kit()` in a class; none where
    /// that is not told. Asked over the whole facts of a file: what a block runs on is read from
    /// its calls, and a surface has none.
    std::optional<bool> extends_what_is_around(SymRef function, std::uint32_t enclosing);

private:
    /// What a block runs on.
    struct Receiver {
        enum class Kind : std::uint8_t {
            none,    // what is around it
            unknown, // an object of some type
            type,
        };
        Kind kind = Kind::none;
        TypeIn type{};
        std::optional<SymRef> cls{}; // `type`, where a file here declares it
        bool sure = true;            // false: what is given the block may be another function
        bool spelled = true;         // false: no file writes `type`, a function of a library has it
        bool library = false;        // of no type here: it has nothing that a bare name means
    };

    /// The classes of a hierarchy, and the names of the bases that are not here.
    struct Hierarchy {
        std::vector<SymRef> classes;
        std::vector<std::string> elsewhere;
    };

    /// The classes of the objects a bare name is asked of, with all they are built on.
    struct Around {
        std::vector<SymRef> classes;
        bool open = false; // and of one that is not told, or not here
    };

    /// What shows an extension to a call, the first before the next.
    enum class Shown : std::uint8_t {
        inside, // an object around the call has it
        imported,
        package,
        star,
    };

    /// `name` in a block that runs on an object whose type nobody tells: a member of any class,
    /// or what it is around the block; none where no class has such a member.
    Outcome of_any_object(std::string_view name, extract::RefContext context,
                          std::uint32_t enclosing);
    /// `Companion.open()`: of the companions of the classes around.
    Outcome of_own_companion(std::string_view name, extract::RefContext context,
                             std::uint32_t enclosing);

    /// The innermost block around byte `at`, or kNone.
    std::uint32_t block_at(std::uint32_t at) const;
    const Receiver& receiver(std::uint32_t block);
    /// That of a lambda given to the call whose name begins at byte `callee`.
    Receiver given_to(std::uint32_t callee);
    Receiver taken_by(std::uint32_t callee); // the same, and leaves the lookup in its call
    Receiver of_type(const TypeIn& type);
    /// That of the function or property `def`, an extension of this file.
    Receiver receiver_of(std::uint32_t def);
    /// The type that `hint` says a value has; Kind::none: it is a class itself.
    Receiver value(const TypeHint& hint, std::uint32_t enclosing);
    /// The one that the last parameter of `function` gives to a lambda.
    Receiver last_parameter(SymRef function);
    /// The same of a type as it is spelled: `suspend Box.(Int)->Unit`, or an alias of one.
    Receiver function_type(TypeIn type, int aliases = 0);

    const Hierarchy& hierarchy(SymRef cls);
    /// Whether `on` is of the type that extension `of` is written for.
    bool fits(const Receiver& on, SymRef of);

    /// What `extension` is called on where nothing is written before it.
    struct CalledOn {
        bool told = true; // false: something around `enclosing` may be of its type
        std::optional<Receiver> object{};
    };

    CalledOn around(SymRef extension, std::uint32_t enclosing);
    /// `name` on `on` may mean something that is not here: a member, which comes before any
    /// extension, of a library's class or of one that is built on it; or a library's extension.
    bool may_have_other(const Receiver& on, SymRef extension, std::string_view name);

    Around around(std::uint32_t enclosing);
    std::optional<Shown> shown(SymRef extension, std::string_view name, const Around& around);
    /// A class here has a member of the name, no extension.
    bool has_member(std::string_view name, extract::RefContext context);
    /// `String`, `Int`: a class of the language, as `file` spells it, not `vendor.String`. It is
    /// built on none of the others.
    bool built_in(FileId file, std::string_view type);
    /// What `file` imports by the first name of `type`, `java.io.File`, or writes whole; empty
    /// where nothing says.
    std::string_view imported_as(FileId file, std::string_view type);
    /// `type`, which no file here declares, and the receiver of `extension` have one name: no
    /// import says that they are two classes.
    bool may_be_one(const TypeIn& type, SymRef extension);

    /// `ref` is an extension that no import or package shows to this file as `called`.
    bool unseen_extension(SymRef ref, std::string_view called);
    /// A `val` that is given its value where it is declared, or in its class.
    bool never_written(SymRef ref, std::uint32_t enclosing) const;

    /// Blocks one inside another: no deeper than anybody writes.
    static constexpr int kMostBlocks = 32;

    Lookup& in_;
    std::vector<std::uint32_t> parents_; // of each block, the one around it
    std::vector<std::optional<Receiver>> receivers_;
    std::map<std::pair<FileId, std::uint32_t>, Hierarchy> hierarchies_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_KOTLIN_LOOKUP_HPP
