// One MSBuild document (a .csproj, a Directory.Build.props or .targets) read as
// data: the SDKs it names, the property assignments, and the Compile and Using item
// operations in document order — what decides which files a C# project compiles
// and which namespaces its global usings name. Nothing is evaluated here; what
// cannot be evaluated without MSBuild (a condition, a property reference, an
// import, a target) is marked so, for csharp_projects to answer `maybe`.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_HPP

#include "xml.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// A three-valued answer, ordered no < maybe < yes.
enum class Tri : std::uint8_t { no, maybe, yes };

constexpr Tri tri_max(Tri a, Tri b) noexcept {
    return a < b ? b : a;
}

constexpr Tri tri_min(Tri a, Tri b) noexcept {
    return a < b ? a : b;
}

constexpr Tri tri_not(Tri a) noexcept {
    return a == Tri::yes ? Tri::no : a == Tri::no ? Tri::yes : Tri::maybe;
}

/// `<Compile Include=... Exclude=...>`, `<Compile Remove=...>`, `<Using Include=...>`,
/// `<Using Update=...>`, `<ProjectReference Include=...>`, an item definition.
struct ItemOp {
    bool remove = false;
    /// Changes the metadata of the items it names that exist before it, never which
    /// items there are: an Update, an item definition (of every item: no values).
    bool update = false;
    /// The Include (Remove, Update) list split at ';', trimmed, `\` written as `/`.
    std::vector<std::string> values;
    std::vector<std::string> excludes;
    /// No Condition on it or on anything around it.
    bool certain = true;
    /// No property, item or metadata reference in it: what it names is known.
    bool evaluable = true;
    /// Acts after every evaluated item, in any document: a target's (it runs at build
    /// time), an item definition's (it holds for every item of the type).
    bool late = false;
    /// Whether its items do what is modelled (a Using puts its namespace in scope, a
    /// ProjectReference references the assembly): no for an alias, maybe when the
    /// metadata deciding it is not known. An update's: what it leaves them doing.
    Tri does = Tri::yes;
    /// A Using that is (or may be made) static: `global using static N.C;` brings C's
    /// extensions, of N or not: it may put any namespace in scope.
    bool names_any = false;
};

struct PropertySet {
    std::string name;
    std::string value; // trimmed
    bool certain = true;
};

struct MsBuildDoc {
    /// `<Project Sdk="A;B/1.0">`, `<Sdk Name>`, `<Import Sdk>`: names without versions.
    std::vector<std::string> sdks;
    /// An `<Import>` of another file: anything may be in it.
    bool opaque = false;
    std::vector<PropertySet> properties;
    std::vector<ItemOp> compile;
    /// Using items, aliased or not (`does`), and the updates of their Alias or Static.
    std::vector<ItemOp> usings;
    /// ProjectReference items, and the updates of their ReferenceOutputAssembly or
    /// Aliases (`does`: an assembly not referenced, or under an extern alias).
    std::vector<ItemOp> references;
};

/// No property, item or metadata reference (or property function) in `s`: it means
/// what it says, without MSBuild to evaluate it.
bool msbuild_literal(std::string_view s) noexcept;

/// An MSBuild list (`a;b`) split at ';', trimmed, `\` written as `/`.
std::vector<std::string> msbuild_list(std::string_view list);

/// `project` is the document's root element.
MsBuildDoc read_msbuild(const XmlElement& project);

/// Whether workspace-relative `path` matches the MSBuild glob `pattern`
/// (workspace-relative, `/`-separated; `*`, `?` and `**` as a whole segment):
/// maybe when it matches in another case only (Windows matches it, Linux does not),
/// the pattern is not one this reads, or past its leading fixed segments it or the
/// path is longer than a fixed budget of segments (the match's cost is bounded).
Tri glob_matches(std::string_view pattern, std::string_view path);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_HPP
