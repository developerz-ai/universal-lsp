// Which method a method overrides or implements: an edge from it to the nearest one of its
// name on each way up its class's bases, `overrides`, provenance `resolved` where that is
// proven and `heuristic` where it may be another overload, or no override at all.
//
// A call through the base may reach the overrider, so this edge is what makes `impact` of an
// interface's method find what implements it. It is of the overrider's file: a save of the
// base's reaches it through the names asked for here, as a call's does.
//
// By language, what proves it (each in override_rules.cpp):
//   Python, Ruby, PHP, Dart, GDScript,         a class has one method of a name
//   JavaScript, TypeScript
//   Java, C#, Kotlin, Swift, C++               the parameters, as each file names the types
//                                              TypeScript: an object literal's, the type it is
//                                              written for (Defs::receiver, member_paths.cpp)
//   Rust                                       the trait the `impl` is of (Defs::receiver)
//   Go                                         a type has every method of the interface, with
//                                              its parameters and results (go_interfaces.cpp)
//   Elixir                                     a `@callback` of a behaviour the module names, or
//                                              a function of the protocol a `defimpl` is of,
//                                              with as many arguments (elixir_callbacks.cpp)
//   any other                                  the word `override`, and one method it can mean
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_OVERRIDES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_OVERRIDES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/resolve/types.hpp"
#include "lookup.hpp"
#include "tri.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// Whether two C++ functions of one name take the same (cpp_overloads.cpp).
Tri cpp_same_parameters(const extract::FileFacts& own, std::uint32_t def,
                        const extract::FileFacts& base, std::uint32_t overridden);

/// How a language tells which of its bases' methods one overrides.
struct OverrideRule {
    enum class By : std::uint8_t { name, signature, word };

    By by = By::word;
    bool fields = false;  // a property overrides one too
    bool statics = false; // a class method overrides a class method
    /// Nothing overrides without the word `override`; but, `protocols`, what an interface
    /// asks for.
    bool marked = false;
    bool protocols = false;
    bool objects = false; // a method of an object literal overrides that of its type
};

class Overrides {
public:
    /// Of the methods of `file`, which `lookup` is of.
    Overrides(Workspace& ws, FileId file, Lookup& lookup, std::vector<ResolvedEdge>& out);

    void add();

    /// Whether method `own` of the file takes the same as `base`, and so overrides or hides it.
    Tri same(SymRef own, SymRef base);

private:
    using Key = std::pair<FileId, std::uint32_t>;

    /// The bases of a class, in the order it names them.
    struct Bases {
        std::vector<SymRef> classes;
        std::vector<SymRef> parts; // of a C# base, or another class of its name each
        bool every = true;         // false: one is not here
    };

    /// Own method, by its place among those of the name -> what it may override.
    struct Match {
        std::uint32_t own;
        SymRef overridden;
        Tri same;
    };

    /// The methods of one name in one class, while its bases are asked.
    struct Asking {
        SymRef cls;
        Sid name;
        std::vector<std::uint32_t> own;
        std::map<Key, std::uint64_t> asked; // a base -> bits of `own`
        std::vector<Match> found;
        bool closed = true; // every base is known
        bool guess = false; // of a part of a class that may be another class
        bool of = false;    // `own` are the accessors of a property called `name`
    };

    /// Methods of one name in one class whose bases are asked together: a bit each.
    static constexpr std::size_t kMostOverloads = 64;

    const FileRecord& rec(FileId file) const { return ws_.records[file]; }

    const Bases& bases(SymRef cls);
    /// The definitions called `name` written in class `cls` itself.
    std::vector<std::uint32_t> members(SymRef cls, Sid name) const;
    /// Method `def` is the first of its name in its class, and asks for all.
    bool first(std::uint32_t def) const;
    void of_name(SymRef cls, Sid name, std::vector<std::uint32_t> own);
    void above(Asking& asking, SymRef cls, std::uint64_t own);
    void ask(Asking& asking, SymRef base, std::uint64_t own);
    std::uint64_t at(Asking& asking, SymRef base, std::uint64_t own);
    void settle(const Asking& asking);
    /// Whether C++ finds `method` by its object: it says so, or overrides one that does.
    Tri virtually(SymRef method);
    void ruby(SymRef cls, std::uint32_t def);
    void rust(std::uint32_t def);
    void object(std::uint32_t def);
    void edge(std::uint32_t own, SymRef overridden, bool sure);

    /// Component `def` of a Java record, whose accessor nobody writes: it is that method.
    bool is_accessor(std::uint32_t def) const;
    /// `int x() {}` that record `Point(int x)` writes itself, where it does.
    std::optional<std::uint32_t> written_accessor(std::uint32_t component) const;

    // override_rules.cpp
    bool may_override(std::uint32_t def) const;
    bool may_be_overridden(SymRef own, SymRef base) const;
    Tri same_parameters(SymRef own, SymRef base);
    Tri same_type(SymRef own, std::string_view a, SymRef base, std::string_view b);
    Tri same_name(SymRef own, SymRef base, std::string_view type);

    // overrides_across.cpp
    Tri same_across(SymRef own, SymRef base);
    Tri same_type_across(SymRef own, std::string_view a, SymRef base, std::string_view b);
    /// Methods `own` of `cls`, called `name`, over the properties they are the accessors of.
    void of_properties(SymRef cls, Sid name, const std::vector<std::uint32_t>& own);
    bool accesses(SymRef property) const;
    // overrides_expected.cpp
    /// Kotlin's `actual` definition `def` over the `expect` one of its name.
    void expected(std::uint32_t def);
    // elixir_callbacks.cpp
    void elixir(std::uint32_t def);
    /// The function `own` has the arguments of `asked`, which a behaviour or protocol asks for.
    Tri takes_as_many(std::uint32_t own, SymRef asked) const;
    /// The modules that `module` says `use` of, whose macro may say `@behaviour` in it.
    const std::vector<SymRef>& used(std::uint32_t module);

    // overrides_mixed.cpp
    /// The methods of a Ruby module or a PHP trait over those of the classes it is mixed into.
    void of_mixins();
    bool of_a_mixin(std::uint32_t def) const;
    /// PHP: the methods `name` that classes with `use` of `trait` have from their bases.
    /// A vector is a complete answer, possibly empty. On budget overflow, return nullopt
    /// without any targets; keep the dependencies the walk consulted.
    std::optional<std::vector<SymRef>> beside_trait(SymRef trait, std::string_view name,
                                                    std::set<Key>& asked);

    // go_interfaces.cpp
    struct GoType {
        std::string name;
        std::string_view directory;
    };

    void go(std::uint32_t def);
    Tri go_has(const GoType& type, SymRef interface);
    Tri go_method(const GoType& type, SymRef wanted);
    Tri go_same(SymRef own, SymRef wanted);
    /// `type` with each name in it told apart by its package; `sure` false where one is not.
    std::string go_spelled(FileId file, std::string_view type, bool& sure);

    Workspace& ws_;
    FileId file_;
    Lookup& lookup_;
    const FileRecord& self_;
    const extract::FileFacts& facts_;
    std::vector<ResolvedEdge>& out_;
    const parse::Language* language_;
    OverrideRule rule_;
    std::map<Key, Bases> bases_;
    std::map<Key, Tri> virtual_;
    std::map<std::uint32_t, std::vector<SymRef>> used_;                    // by module
    std::map<std::tuple<std::string, FileId, std::uint32_t>, Tri> go_has_; // type, interface
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_OVERRIDES_HPP
