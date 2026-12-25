#include "engine/update/release.hpp"

#include "engine/core/handles.hpp"

#include <yyjson.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <system_error>

namespace ulsp::update {
namespace {

core::ProtocolError bad_json(const std::string& problem) {
    return core::ProtocolError("update::parse_releases", problem,
                               "the GitHub API answered unexpectedly; retry later");
}

std::optional<std::uint32_t> number(std::string_view text) {
    if (text.empty() || (text.size() > 1 && text.front() == '0')) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::vector<std::string_view> split(std::string_view text, char sep) {
    std::vector<std::string_view> parts;
    while (true) {
        const std::size_t at = text.find(sep);
        parts.push_back(text.substr(0, at));
        if (at == std::string_view::npos) {
            return parts;
        }
        text.remove_prefix(at + 1);
    }
}

bool all_digits(std::string_view s) {
    return !s.empty() && std::ranges::all_of(s, [](char c) { return c >= '0' && c <= '9'; });
}

/// SemVer §11.4: numeric identifiers compare numerically and sort before
/// alphanumeric ones; a shorter list of equal identifiers sorts first.
std::strong_ordering compare_prerelease(std::string_view a, std::string_view b) {
    if (a.empty() || b.empty()) {
        return a.empty() <=> b.empty(); // a release outranks any prerelease
    }
    const std::vector<std::string_view> left = split(a, '.');
    const std::vector<std::string_view> right = split(b, '.');
    for (std::size_t i = 0; i < std::min(left.size(), right.size()); ++i) {
        const bool ln = all_digits(left[i]);
        const bool rn = all_digits(right[i]);
        if (ln && rn) {
            if (left[i].size() != right[i].size()) {
                return left[i].size() <=> right[i].size();
            }
        } else if (ln != rn) {
            return ln ? std::strong_ordering::less : std::strong_ordering::greater;
        }
        if (const auto c = left[i].compare(right[i]); c != 0) {
            return c <=> 0;
        }
    }
    return left.size() <=> right.size();
}

const char* string_of(yyjson_val* object, const char* key) {
    return yyjson_get_str(yyjson_obj_get(object, key));
}

/// One release object; empty for a draft or a tag that is not an engine version.
core::Result<std::optional<Release>> parse_one(yyjson_val* item, std::size_t index) {
    const char* tag = string_of(item, "tag_name");
    if (tag == nullptr) {
        return core::fail(bad_json("release #" + std::to_string(index) + " has no tag_name"));
    }
    const std::string_view tag_view(tag);
    const std::optional<Version> version = parse_version(tag_view);
    if (yyjson_get_bool(yyjson_obj_get(item, "draft")) || !tag_view.starts_with('v') || !version) {
        return std::optional<Release>{}; // graph-lite-v*, drafts, anything not an engine version
    }
    Release release{tag, *version, yyjson_get_bool(yyjson_obj_get(item, "prerelease")), {}, {}};
    if (const char* published = string_of(item, "published_at"); published != nullptr) {
        release.published = parse_utc(published);
    }
    yyjson_val* assets = yyjson_obj_get(item, "assets");
    std::size_t asset_index = 0;
    std::size_t asset_count = 0;
    yyjson_val* asset = nullptr;
    yyjson_arr_foreach(assets, asset_index, asset_count, asset) {
        const char* name = string_of(asset, "name");
        const char* url = string_of(asset, "browser_download_url");
        if (name == nullptr || url == nullptr) {
            return core::fail(
                bad_json("an asset of " + release.tag + " lacks name or browser_download_url"));
        }
        release.assets.emplace(name, url);
    }
    return std::optional<Release>(std::move(release));
}

} // namespace

std::string Version::to_string() const {
    std::string out =
        std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
    return prerelease.empty() ? out : out + "-" + prerelease;
}

std::strong_ordering Version::operator<=>(const Version& other) const {
    if (const auto c = major <=> other.major; c != 0) {
        return c;
    }
    if (const auto c = minor <=> other.minor; c != 0) {
        return c;
    }
    if (const auto c = patch <=> other.patch; c != 0) {
        return c;
    }
    return compare_prerelease(prerelease, other.prerelease);
}

std::optional<Version> parse_version(std::string_view text) {
    if (text.starts_with('v')) {
        text.remove_prefix(1);
    }
    Version version;
    const std::size_t dash = text.find('-');
    if (dash != std::string_view::npos) {
        version.prerelease = std::string(text.substr(dash + 1));
        for (const std::string_view id : split(version.prerelease, '.')) {
            const bool ok = !id.empty() && std::ranges::all_of(id, [](char c) {
                return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                       c == '-';
            });
            if (!ok || (all_digits(id) && id.size() > 1 && id.front() == '0')) {
                return std::nullopt;
            }
        }
        text = text.substr(0, dash);
    }
    const std::vector<std::string_view> parts = split(text, '.');
    if (parts.size() != 3) {
        return std::nullopt;
    }
    const auto major = number(parts[0]);
    const auto minor = number(parts[1]);
    const auto patch = number(parts[2]);
    if (!major || !minor || !patch) {
        return std::nullopt;
    }
    version.major = *major;
    version.minor = *minor;
    version.patch = *patch;
    return version;
}

std::optional<std::chrono::system_clock::time_point> parse_utc(std::string_view text) {
    constexpr std::string_view shape = "0000-00-00T00:00:00Z";
    if (text.size() != shape.size()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < shape.size(); ++i) {
        const bool digit = text[i] >= '0' && text[i] <= '9';
        if (shape[i] == '0' ? !digit : text[i] != shape[i]) {
            return std::nullopt;
        }
    }
    const auto at = [&](std::size_t start, std::size_t length) {
        unsigned value = 0;
        for (const char digit : text.substr(start, length)) {
            value = value * 10 + static_cast<unsigned>(digit - '0');
        }
        return value;
    };
    const std::chrono::year_month_day day{std::chrono::year{static_cast<int>(at(0, 4))},
                                          std::chrono::month{at(5, 2)}, std::chrono::day{at(8, 2)}};
    // Within what the clock of every platform holds (nanoseconds, from 1677 to 2262).
    if (!day.ok() || day.year() < std::chrono::year{1970} || day.year() > std::chrono::year{2255} ||
        at(11, 2) > 23 || at(14, 2) > 59 || at(17, 2) > 60) {
        return std::nullopt;
    }
    return std::chrono::sys_days{day} + std::chrono::hours{at(11, 2)} +
           std::chrono::minutes{at(14, 2)} + std::chrono::seconds{at(17, 2)};
}

core::Result<std::vector<Release>> parse_releases(std::string_view json) {
    const core::YyjsonDoc doc(yyjson_read(json.data(), json.size(), 0));
    if (!doc) {
        return core::fail(bad_json("the release list is not JSON"));
    }
    yyjson_val* root = yyjson_doc_get_root(doc.get());
    if (!yyjson_is_arr(root) && !yyjson_is_obj(root)) {
        return core::fail(bad_json("the release metadata is neither a JSON array nor an object"));
    }
    std::vector<Release> releases;
    if (yyjson_is_obj(root)) {
        core::Result<std::optional<Release>> one = parse_one(root, 0);
        if (!one) {
            return core::fail(one.error());
        }
        if (std::optional<Release>& release = one.value(); release.has_value()) {
            releases.push_back(std::move(release.value()));
        }
        return releases;
    }
    std::size_t index = 0;
    std::size_t count = 0;
    yyjson_val* item = nullptr;
    yyjson_arr_foreach(root, index, count, item) {
        core::Result<std::optional<Release>> one = parse_one(item, index);
        if (!one) {
            return core::fail(one.error());
        }
        if (std::optional<Release>& release = one.value(); release.has_value()) {
            releases.push_back(std::move(release.value()));
        }
    }
    return releases;
}

core::Result<Release> select_release(const std::vector<Release>& releases, Channel channel,
                                     const std::optional<Version>& pinned) {
    const Release* best = nullptr;
    for (const Release& release : releases) {
        if (pinned) {
            if (release.version == *pinned) {
                return release;
            }
            continue;
        }
        if (channel == Channel::stable &&
            (release.prerelease || !release.version.prerelease.empty())) {
            continue;
        }
        if (best == nullptr || release.version > best->version) {
            best = &release;
        }
    }
    if (best == nullptr) {
        if (pinned) {
            return core::fail(core::ConfigError(
                "update::select_release", "no release tagged v" + pinned->to_string(),
                "pick a version listed at "
                "https://github.com/developerz-ai/universal-lsp/releases"));
        }
        return core::fail(core::ConfigError(
            "update::select_release",
            channel == Channel::stable ? "no stable release yet" : "no release yet",
            channel == Channel::stable ? "try --channel beta, or wait for a release"
                                       : "wait for a release, or build from source"));
    }
    return *best;
}

} // namespace ulsp::update
