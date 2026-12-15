// Where `ulsp plugin install <git-url>[@<ref>]` gets a plugin from: a git
// repository on a forge, fetched as the forge's own tarball of one ref over
// HTTPS — no git process, no git protocol (ADR 0018).
#ifndef ULSP_ENGINE_INSTALL_PLUGIN_SOURCE_HPP
#define ULSP_ENGINE_INSTALL_PLUGIN_SOURCE_HPP

#include <string>
#include <string_view>

namespace ulsp::install {

struct PluginSource {
    std::string git;          // as ulsp.lock keeps it (plugin/lockfile.hpp `is_source_url`)
    std::string ref = "HEAD"; // a tag, a branch, a full commit id, or the default branch
};

/// `<git-url>` or `<git-url>@<ref>`. Throws `ConfigError` naming the argument
/// and the fix: not https, credentials in the URL, a query, a ref that is not
/// a ref name.
PluginSource parse_plugin_source(std::string_view argument);

/// The one spelling of a repository URL, for asking "is this the repository
/// that pin names?": no trailing `/` or `.git`, scheme and host in lower case.
/// `https://GitHub.com/o/toy.git/` and `https://github.com/o/toy` are one
/// repository. The path keeps its case: forges differ on whether it matters.
std::string repository_key(std::string_view git);

/// The forge's gzip tarball of `ref`:
///   gitlab.com, gitlab.*   <repo>/-/archive/<ref>/<name>-<ref>.tar.gz
///   everything else        <repo>/archive/<ref>.tar.gz   (GitHub, Gitea, Forgejo, Codeberg)
/// where <repo> is `repository_key(git)`: the host is matched, and sent, in
/// lower case.
std::string archive_url(std::string_view git, std::string_view ref);

} // namespace ulsp::install

#endif // ULSP_ENGINE_INSTALL_PLUGIN_SOURCE_HPP
