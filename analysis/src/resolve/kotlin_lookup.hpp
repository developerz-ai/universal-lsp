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

class Lookup;

/// Whether file `from` can name `ref` at all, of Kotlin: not what is private to another file, nor
/// what is only compiled for other platforms.
bool kotlin_sees(Workspace& ws, FileId from, SymRef ref);

class KotlinLookup {
public:
    explicit KotlinLookup(Lookup& lookup);

    /// What bare `name` is of the objects the lambdas around it run on; none: of none.
    Outcome of_lambdas(std::string_view name, extract::RefContext context);

    /// `o`, what reference `ref` means, without what its file cannot mean; a candidate where
    /// that is not sure.
    void limit(Outcome& o, std::uint32_t ref);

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
    };

    /// The classes of a hierarchy, and the names of the bases that are not here.
    struct Hierarchy {
        std::vector<SymRef> classes;
        std::vector<std::string> elsewhere;
    };

    /// The innermost block around byte `at`, or kNone.
    std::uint32_t block_at(std::uint32_t at) const;
    const Receiver& receiver(std::uint32_t block);
    /// That of a lambda given to the call whose name begins at byte `callee`.
    Receiver given_to(std::uint32_t callee);
    Receiver taken_by(std::uint32_t callee); // the same, and leaves the lookup in its call
    Receiver of_type(const TypeIn& type);
    /// The one that the last parameter of `function` gives to a lambda.
    Receiver last_parameter(SymRef function);
    /// The same of a type as it is spelled: `suspend Box.(Int)->Unit`, or an alias of one.
    Receiver function_type(TypeIn type, int aliases = 0);

    const Hierarchy& hierarchy(SymRef cls);
    /// Whether `on` is of the type that extension `of` is written for.
    bool fits(const Receiver& on, SymRef of);
    /// Whether an object that `extension` can be called on is around `enclosing`.
    bool called_bare(SymRef extension, std::uint32_t enclosing);

    /// `ref` is an extension that no import or package shows to this file as `called`.
    bool unseen_extension(SymRef ref, std::string_view called);
    /// A `val` that is given its value where it is declared, or in its class.
    bool never_written(SymRef ref, std::uint32_t enclosing) const;

    Lookup& in_;
    std::vector<std::uint32_t> parents_; // of each block, the one around it
    std::vector<std::optional<Receiver>> receivers_;
    std::map<std::pair<FileId, std::uint32_t>, Hierarchy> hierarchies_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_KOTLIN_LOOKUP_HPP
