#include "engine/install/plugin_source.hpp"

#include "engine/core/error.hpp"
#include "engine/plugin/lockfile.hpp"

#include <algorithm>

namespace ulsp::install {
namespace {

core::ConfigError bad_source(std::string_view argument, const std::string& problem,
                             const std::string& fix) {
    // Never the argument as typed: a refused URL may carry a token.
    return core::ConfigError("ulsp plugin install",
                             "'" + plugin::redacted_url(argument) + "' " + problem, fix);
}

/// `git` without a trailing `/` or `.git`.
std::string_view repository(std::string_view git) {
    while (git.ends_with('/')) {
        git.remove_suffix(1);
    }
    if (git.ends_with(".git")) {
        git.remove_suffix(4);
    }
    return git;
}

} // namespace

PluginSource parse_plugin_source(std::string_view argument) {
    const std::size_t scheme = argument.find("://");
    const std::size_t path =
        scheme == std::string_view::npos ? scheme : argument.find('/', scheme + 3);
    if (path == std::string_view::npos || repository(argument.substr(path)).size() < 2) {
        throw bad_source(argument, "is not a repository URL",
                         "write https://<host>/<owner>/<repo>, optionally followed by @<ref>");
    }
    PluginSource source;
    // The first '@' of the path: a ref may hold '/', a repository path holds no '@'.
    const std::size_t at = argument.find('@', path);
    source.git = std::string(argument.substr(0, at));
    if (at != std::string_view::npos) {
        source.ref = std::string(argument.substr(at + 1));
    }
    if (!plugin::is_source_url(source.git)) {
        throw bad_source(argument, "is not an https repository URL ulsp.lock can hold",
                         "use https:// with no user:password@, query or fragment; the URL is "
                         "checked in, and a private repository is not supported");
    }
    if (!plugin::is_ref_name(source.ref)) {
        throw bad_source(argument, "names a ref that is not a ref name",
                         "write a tag, a branch or a full commit id after the @");
    }
    return source;
}

std::string repository_key(std::string_view git) {
    std::string key(repository(git));
    const std::size_t scheme = key.find("://");
    const std::size_t host_end = key.find('/', scheme == std::string::npos ? 0 : scheme + 3);
    std::transform(
        key.begin(), key.begin() + static_cast<std::ptrdiff_t>(std::min(host_end, key.size())),
        key.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
    return key;
}

std::string archive_url(std::string_view git, std::string_view ref) {
    // The key, not the URL as typed: `GitLab.com` is gitlab.com here as it is
    // when two pins are compared.
    const std::string repo = repository_key(git);
    const std::size_t host_at = repo.find("://") + 3;
    const std::string_view host =
        std::string_view(repo).substr(host_at, repo.find_first_of(":/", host_at) - host_at);
    std::string url(repo);
    if (host == "gitlab.com" || host.starts_with("gitlab.")) {
        std::string flat(ref);
        std::replace(flat.begin(), flat.end(), '/', '-');
        url.append("/-/archive/").append(ref).append("/");
        url.append(repo.substr(repo.rfind('/') + 1)).append("-").append(flat).append(".tar.gz");
    } else {
        url.append("/archive/").append(ref).append(".tar.gz");
    }
    return url;
}

} // namespace ulsp::install
