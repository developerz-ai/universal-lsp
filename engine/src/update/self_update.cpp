#include "engine/update/self_update.hpp"

#include "engine/update/archive.hpp"
#include "engine/update/install_location.hpp"
#include "engine/update/replace.hpp"
#include "engine/version.h"
#include "update/start_check.hpp"

#include <utility>

namespace ulsp::update {
namespace {

/// The largest binary a release may inflate to; today's is ~30 MB.
constexpr std::size_t kMaxBinary = std::size_t{512} << 20U;

HttpOptions api_options(HttpOptions http) {
    http.headers.emplace_back("Accept", "application/vnd.github+json");
    http.headers.emplace_back("X-GitHub-Api-Version", "2022-11-28");
    http.headers.emplace_back("User-Agent", std::string("ulsp/") + ULSP_VERSION_STRING);
    return http;
}

HttpOptions asset_options(HttpOptions http) {
    http.headers.emplace_back("Accept", "application/octet-stream");
    http.headers.emplace_back("User-Agent", std::string("ulsp/") + ULSP_VERSION_STRING);
    return http;
}

core::Result<std::string> body_if_ok(const std::string& url, core::Result<HttpResponse> response) {
    if (!response) {
        return core::fail(response.error());
    }
    const int status = response.value().status;
    if (status != 200) {
        std::string fix = "retry later";
        if (status == 403 || status == 429) {
            fix = "GitHub's unauthenticated API limit (60 requests/hour per IP) was hit; "
                  "retry in an hour";
        }
        return core::fail(
            core::IoError("update::fetch", url + " answered HTTP " + std::to_string(status), fix));
    }
    return std::move(response.value().body);
}

core::Result<std::string> get_ok(const std::string& url, const HttpOptions& http) {
    return body_if_ok(url, http_get(url, http));
}

core::Result<std::string> asset_url(const Release& release, const std::string& name) {
    const auto it = release.assets.find(name);
    if (it == release.assets.end()) {
        return core::fail(core::IntegrityError(
            "update::assets", release.tag + " has no asset '" + name + "'",
            "the release is incomplete; wait for its workflow to finish or pin another version"));
    }
    return it->second;
}

core::Result<std::string> download(const Release& release, const std::string& name,
                                   const HttpOptions& http, std::ostream& log) {
    core::Result<std::string> url = asset_url(release, name);
    if (!url) {
        return url;
    }
    log << "  downloading " << name << '\n';
    return get_ok(url.value(), asset_options(http));
}

/// What `GET <url>` lists.
core::Result<std::vector<Release>> fetch_releases(const std::string& url,
                                                  core::Result<HttpResponse> response) {
    core::Result<std::string> body = body_if_ok(url, std::move(response));
    if (!body) {
        return core::fail(body.error());
    }
    return parse_releases(body.value());
}

core::Result<Release> fetch_release(const UpdateRequest& request) {
    const std::string url = request.pinned
                                ? request.api + "/releases/tags/v" + request.pinned->to_string()
                                : request.api + "/releases?per_page=100";
    core::Result<HttpResponse> response = http_get(url, api_options(request.http));
    if (response && response.value().status == 404 && request.pinned) {
        return select_release({}, request.channel, request.pinned); // "no release tagged vX"
    }
    core::Result<std::vector<Release>> releases = fetch_releases(url, std::move(response));
    if (!releases) {
        return core::fail(releases.error());
    }
    return select_release(releases.value(), request.channel, request.pinned);
}

/// Signature, then checksum, then archive: the binary's bytes are never
/// inflated before the signed checksum vouches for them.
core::Result<std::string> verified_binary(const UpdateRequest& request, const Release& release,
                                          std::ostream& log) {
    core::Result<std::string> sums = download(release, "SHA256SUMS", request.http, log);
    if (!sums) {
        return sums;
    }
    core::Result<std::string> signature =
        download(release, "SHA256SUMS.minisig", request.http, log);
    if (!signature) {
        return signature;
    }
    core::Result<std::string> comment =
        verify_minisign(request.key, signature.value(), sums.value());
    if (!comment) {
        return core::fail(comment.error());
    }
    // Every release is signed by one key: only the comment, signed with the rest, says
    // that these sums are this release's and not an older one's under its tag.
    if (const std::string own = "ulsp " + release.tag + " SHA256SUMS"; comment.value() != own) {
        return core::fail(
            core::IntegrityError("update::signature",
                                 "the signature of " + release.tag + " is for '" + comment.value() +
                                     "', not '" + own + "'",
                                 "do not install it; report it at the project's repository"));
    }
    log << "  signature ok (" << comment.value() << ")\n";
    auto listed = parse_sums(sums.value());
    if (!listed) {
        return core::fail(listed.error());
    }
    const std::string tarball = "ulsp-" + request.release_target + ".tar.gz";
    core::Result<std::string> archive = download(release, tarball, request.http, log);
    if (!archive) {
        return archive;
    }
    if (auto checked = check_sum(listed.value(), tarball, archive.value()); !checked) {
        return core::fail(checked.error());
    }
    log << "  sha256 ok\n";
    core::Result<std::string> tar = gunzip(archive.value(), kMaxBinary + (std::size_t{1} << 20U));
    if (!tar) {
        return tar;
    }
    const std::string member =
        "ulsp-" + request.release_target + "/" + std::string(executable_name());
    core::Result<std::string> binary = tar_member(tar.value(), member);
    if (binary && binary.value().empty()) {
        return core::fail(core::IntegrityError("update::archive", member + " is empty",
                                               "the release is broken; pin another version"));
    }
    return binary;
}

} // namespace

core::Result<std::vector<Release>> recent_releases(const std::string& api,
                                                   const HttpOptions& http) {
    const std::string url = api + "/releases?per_page=20";
    return fetch_releases(url, http_get(url, api_options(http)));
}

core::Result<std::monostate> install_release(const UpdateRequest& request, const Release& release,
                                             std::ostream& log,
                                             std::error_code* target_move_error) {
    if (target_move_error != nullptr) {
        target_move_error->clear();
    }
    log << "ulsp " << request.current.to_string() << " -> " << release.tag << '\n';
    core::Result<std::string> binary = verified_binary(request, release, log);
    if (!binary) {
        return core::fail(binary.error());
    }
    if (request.dry_run) {
        return std::monostate{};
    }
    const Accept ready = [&](const std::filesystem::path& staged) {
        core::Result<std::monostate> starts =
            starts_as(staged, release.version, request.start_limit);
        if (starts && request.still_wanted && !request.still_wanted()) {
            return core::Result<std::monostate>(core::fail(
                core::Cancelled("update::install_release", release.tag + " is not wanted any more",
                                "nothing was replaced")));
        }
        return starts;
    };
    return replace_binary(request.target, binary.value(), ready, target_move_error);
}

core::Result<UpdateOutcome> self_update(const UpdateRequest& request, std::ostream& log) {
    core::Result<Release> release = fetch_release(request);
    if (!release) {
        return core::fail(release.error());
    }
    UpdateOutcome outcome{UpdateOutcome::Kind::up_to_date, request.current,
                          release.value().version};
    const bool newer = release.value().version > request.current;
    // A pinned version is an explicit choice: older (a downgrade) is allowed,
    // the same one is not reinstalled.
    if (request.pinned ? release.value().version == request.current : !newer) {
        return outcome;
    }
    if (request.check_only) {
        outcome.kind = UpdateOutcome::Kind::available;
        return outcome;
    }
    if (auto installed = install_release(request, release.value(), log); !installed) {
        return core::fail(installed.error());
    }
    outcome.kind = request.dry_run ? UpdateOutcome::Kind::verified : UpdateOutcome::Kind::updated;
    return outcome;
}

} // namespace ulsp::update
