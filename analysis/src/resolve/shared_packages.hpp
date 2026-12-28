// Files of two languages in one package, as Java's and Kotlin's are. What one sees of the
// other is not what is written but the class files it becomes: its types by their names, what
// a file declares outside every type as members of a class (`UtilKt.run()`), a property as the
// methods that read and write it. Which languages those are, and what each makes of its own,
// the plugins say (`receivers.family` with `unseen_names = "package"`, `receivers.elsewhere`):
// nothing here knows one by its name.
//
// In a workspace without two such languages (QualifiedNames::mixed) nothing here is asked.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_SHARED_PACKAGES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_SHARED_PACKAGES_HPP

#include "lookup.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// `a` and `b` are of two languages whose files share packages.
bool shares_packages(const FileRecord& a, const FileRecord& b) noexcept;

/// `def`, outside every type of `there`, is seen by its name alone where `reader` sees its
/// package: in another language, a type that has a class file. An alias of one has none.
bool seen_bare(const FileRecord& reader, const FileRecord& there, std::uint32_t def);

/// The name of the class that the others of its family see what `record`, at `path`, declares
/// outside its types in; empty when it declares nothing there, or nobody sees it.
std::string file_class(const FileRecord& record, std::string_view path);
/// The same by the path alone: `ending` is the language's (plugin::Elsewhere::file_class). What the
/// file says of itself (`@file:JvmName`) is another one.
std::string file_class(std::string_view path, std::string_view ending);

/// `spec` names that class of `record`: `shop.UtilKt`.
bool names_file_class(const Workspace& ws, const FileRecord& record, std::string_view spec);

/// What a use of kind `edge`, spelled `name` in `from`, is of `def`: a property called by its
/// accessor is read or written, and a method read as a property is called.
graph::EdgeKind through_accessor(const FileRecord& from, const FileRecord& there, std::uint32_t def,
                                 std::string_view name, graph::EdgeKind edge);

/// What the file of `lookup`, which outlives it, sees of the other languages.
class SharedPackages {
public:
    explicit SharedPackages(Lookup& lookup) : in_(lookup) {}

    /// `name` behind a `receiver` that no definition is: a file's class (`UtilKt`,
    /// `shop.UtilKt`), or the field a type's one object is in (`Store.INSTANCE`,
    /// `Store.Companion`). None: it is neither.
    Outcome member(std::string_view receiver, std::string_view name, extract::RefContext context,
                   std::uint32_t enclosing);

    /// `name` of the class of a file, spelled `type`; none: it is none in view.
    Outcome of_file_class(std::string_view type, std::string_view name,
                          extract::RefContext context);

    /// The same of those of `files` whose class `type` is, whole.
    std::vector<SymRef> of_file_classes(std::span<const FileId> files, std::string_view type,
                                        std::string_view name, extract::RefContext context);

    /// `name` is the field of class `owner` that its one object is in, and no property of its
    /// own, or of its companion, is called so.
    bool holds_object(SymRef owner, std::string_view name) const;

    /// Of `found`, what `name` is in class `owner` itself, what the reader sees; where that is
    /// nothing, or may be out of sight, the property or method behind it (accessors.hpp).
    std::vector<SymRef> members(SymRef owner, std::string_view name, extract::RefContext context,
                                std::vector<SymRef> found);

    /// `e` may be `x.name`, x being anything at all.
    bool may_reach(const NameEntry& e) const;
    /// Adds to `found` the properties or methods `x.name` may be behind an accessor.
    void guess(std::string_view name, extract::RefContext context, std::vector<SymRef>& found);

private:
    /// The language that spelled the name asked for has properties, and `there` methods for
    /// them, or the other way round.
    bool reads_properties(const FileRecord& there) const;
    bool gives_properties(const FileRecord& there) const;
    const FileRecord& reader() const;
    /// The rows of `there` that `name` is an accessor of, or the accessors of it: `take` says
    /// which are of the class or file meant.
    template <class Take>
    std::vector<SymRef> behind_accessor(FileId file, std::string_view name,
                                        extract::RefContext context, const Take& take);

    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_SHARED_PACKAGES_HPP
