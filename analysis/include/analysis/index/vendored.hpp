// Which part of a path says its code is someone else's: vendored or generated.
#ifndef ULSP_ANALYSIS_INDEX_VENDORED_HPP
#define ULSP_ANALYSIS_INDEX_VENDORED_HPP

#include <string_view>

namespace ulsp::analysis::index {

/// The directory a vendored or generated file is under, and those below it:
/// `third_party/zlib` of `lib/third_party/zlib/inflate.c`. Empty for the
/// workspace's own code and for a file its name alone marks (`x.pb.go`).
std::string_view vendored_directory(std::string_view path);

} // namespace ulsp::analysis::index

#endif // ULSP_ANALYSIS_INDEX_VENDORED_HPP
