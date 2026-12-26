// What a Scala import names. One statement is several imports, and no node of the grammar spans
// the path of one: `import a.b.{C, D => E, _}, x.y`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_SCALA_IMPORTS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_SCALA_IMPORTS_HPP

#include "analysis/extract/file_facts.hpp"

#include <tree_sitter/api.h>

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// The clauses a file's package is made of, in order: `package a.b`, then `package c`. `last` is
/// the name in one of them.
std::vector<TSNode> scala_package(TSNode last);

struct ScalaImport {
    /// From the root, as Java writes one: `a.b.C`, `a.b.*`.
    std::string spec;
    /// What it is called here; empty for all of a package or object.
    std::string_view name;
};

/// Reads the statements of `facts` in document order; its definitions and package are known.
/// A path that starts with a capital starts at an object of the file or its package, and one
/// that starts with a name imported above goes on from there.
class ScalaImports {
public:
    ScalaImports(const FileFacts& facts, std::string_view source)
        : facts_(facts), source_(source) {}

    std::vector<ScalaImport> of(TSNode statement);

private:
    /// `path` from the root.
    std::string whole(const std::string& path) const;

    const FileFacts& facts_;
    std::string_view source_;
    std::vector<ScalaImport> above_; // those that give a name
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_SCALA_IMPORTS_HPP
