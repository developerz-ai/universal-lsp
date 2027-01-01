// A type that its file is called after, by the text of that file alone: what was indexed of it, or
// what an editor shows.
#ifndef ULSP_ENGINE_SRC_INDEX_OWN_FILE_HPP
#define ULSP_ENGINE_SRC_INDEX_OWN_FILE_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace ulsp::indexer {

/// Whether `def` of `facts`, those of the file at `path`, is a type of its top, and the file is
/// called as that is, with `ending` behind it.
bool has_its_name(const analysis::extract::FileFacts& facts, std::uint32_t def,
                  std::string_view path, std::string_view ending);

/// The path that the file at `path` has to have once its `def` is called `new_name`: no compiler
/// takes Java's `public class Chest` of a Till.java. "" where it may stay what it is.
std::string java_file_after(const analysis::extract::FileFacts& facts, std::uint32_t def,
                            std::string_view path, std::string_view new_name);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_OWN_FILE_HPP
