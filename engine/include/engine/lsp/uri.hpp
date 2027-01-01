// `file://` URIs <-> filesystem paths (RFC 8089, RFC 3986 percent-encoding).
// The one place a document URI becomes a path: everything past it works in
// paths, and a URI going back out is built here.
#ifndef ULSP_ENGINE_LSP_URI_HPP
#define ULSP_ENGINE_LSP_URI_HPP

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::lsp {

/// The local path of a `file:` URI (`file:///a%20b/c.ts` -> `/a b/c.ts`; on
/// Windows `file:///c%3A/x` -> `c:/x`). nullopt for another scheme (`untitled:`) or
/// a remote authority (`file://host/x`). Throws `ProtocolError` for a
/// malformed percent escape and for a zero byte — a client bug, named with the URI.
std::optional<std::filesystem::path> uri_to_path(std::string_view uri);

/// `file://` + the absolute path, percent-encoded except RFC 3986 unreserved
/// characters and `/` (a Windows drive colon is encoded, as VS Code does).
std::string path_to_uri(const std::filesystem::path& absolute);

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_URI_HPP
