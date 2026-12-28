// A file's facts as the resolver holds them, in two parts. The *surface* —
// definitions, imports, bindings, test markers, and inheritance references —
// is what another file's lookup and the graph's nodes read. A source that
// keeps its facts encoded can decode other references and literals only while
// resolving the file itself (docs/engine/performance.md).
#ifndef ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP
#define ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace ulsp::analysis::resolve {

class FactsSource {
public:
    FactsSource() = default;
    virtual ~FactsSource() = default;
    FactsSource(const FactsSource&) = delete;
    FactsSource& operator=(const FactsSource&) = delete;
    FactsSource(FactsSource&&) = delete;
    FactsSource& operator=(FactsSource&&) = delete;

    /// Includes inheritance rows in `refs`. Other references and literals
    /// may be omitted. The same object for the source's life.
    virtual const extract::FileFacts& surface() const = 0;

    /// Every column. The pointer owns what it points at: a source may decode
    /// it for the caller alone.
    virtual std::shared_ptr<const extract::FileFacts> full() const = 0;
};

/// Leaves of `facts` what a source that keeps them encoded has to give as its surface: no
/// code spans or doc comments, of the literals those that set where constants are autoloaded
/// from, for every file (Autoload), and of the references only the `inherit` ones, a class's
/// bases, which another file's member lookup walks, and the writes of members, which say that
/// another file's `api` may hold something else. In order, every column, so a row of theirs is
/// not the row it was. Parameters stay: another file's keyword label binds one.
void reduce_to_surface(extract::FileFacts& facts);

/// Whether a literal of `facts`, whole or a surface, says where constants are autoloaded from.
bool sets_autoload(const extract::FileFacts& facts);

/// Whether something of `facts` is in a table of the resolver that is asked by no name of the file
/// and by no package: of C and C++ nearly all, elsewhere what few files say, a `global using`, a
/// `#[path]`, a `@file:JvmName`, a PHP function with a capital. A saved workspace's are read at
/// the start (Saved).
bool found_by_no_name(const extract::FileFacts& facts);

/// What stands for a package (FileFacts::package) where a cache keeps one: 0 for none. Two may
/// share one; the files say.
std::uint32_t package_key(std::string_view package);

/// Facts already in memory: surface and full are the facts themselves.
std::shared_ptr<const FactsSource> in_memory(std::shared_ptr<const extract::FileFacts> facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_FACTS_SOURCE_HPP
