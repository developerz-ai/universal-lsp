#include "engine/index/unread_files.hpp"

#include "engine/workspace/workspace.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

/// The language of a file nobody read, where a caller may stand in it: `set` by the settings, or
/// else what its name says. nullptr: it is no source.
const analysis::parse::Language* source_language(const analysis::parse::LanguageRegistry& languages,
                                                 std::string_view path, std::string_view set) {
    const auto* language = set.empty() ? languages.detect(path, {}) : languages.find_by_name(set);
    return language != nullptr && records_calls(*language) ? language : nullptr;
}

/// Whether the first line alone says what the file is: a script `deploy` begins with `#!`. The name
/// of one with an extension that no language has says that it is none, mostly.
bool known_by_its_text(const analysis::parse::LanguageRegistry& languages, std::string_view path,
                       std::string_view set) {
    return set.empty() && path.substr(path.rfind('/') + 1).find('.') == std::string_view::npos &&
           languages.detect(path, {}) == nullptr;
}

} // namespace

bool records_calls(const analysis::parse::Language& language) {
    constexpr std::string_view capture = "@reference.call";
    const auto& queries = language.sources();
    return queries.tags.find(capture) != std::string_view::npos ||
           queries.facts.find(capture) != std::string_view::npos;
}

bool holds_calls(const analysis::parse::LanguageRegistry& languages, std::string_view path,
                 std::string_view set) {
    return source_language(languages, path, set) != nullptr;
}

bool holds_code(std::span<const RecordPtr> indexed,
                const analysis::parse::LanguageRegistry& languages) {
    std::set<std::string_view> not_code;
    return std::ranges::any_of(indexed, [&](const RecordPtr& record) {
        if (!record->extracted || not_code.contains(record->extracted->summary().language)) {
            return false;
        }
        const std::string_view id = record->extracted->summary().language;
        const auto* language = languages.find_by_name(id);
        const bool code = language != nullptr && records_calls(*language);
        if (!code) {
            not_code.insert(id);
        }
        return code;
    });
}

std::string why_unread(const FileRecord& record) {
    if (record.is_config()) {
        return {};
    }
    const Extracted& extracted = *record.extracted;
    if (!extracted.failure.empty()) {
        return "its extraction failed: " + extracted.failure;
    }
    if (!extracted.summary().unparsed) {
        return {};
    }
    using analysis::extract::SkipReason;
    switch (extracted.facts().skip) {
    case SkipReason::minified:
        return "minified, its lines are too long for source";
    case SkipReason::too_large:
        return extracted.summary().language == "json" ? "JSON over 64 KiB, taken for data"
                                                      : "too large to parse";
    case SkipReason::binary:
        return "binary";
    case SkipReason::none:
        break;
    }
    return "not parsed";
}

std::vector<UnreadFile> unread_among(const IndexSnapshot& snap,
                                     std::span<const std::uint32_t> nodes) {
    std::map<std::string, std::string> found;
    for (const auto node : nodes) {
        const auto& record = *snap.files()[snap.graph().ref(node).file];
        if (auto why = why_unread(record); !why.empty()) {
            found.emplace(record.path, std::move(why));
        }
    }
    std::vector<UnreadFile> out;
    out.reserve(found.size());
    for (auto& [path, reason] : found) {
        out.push_back({path, std::move(reason)});
    }
    return out;
}

std::shared_ptr<const std::vector<UnreadFile>>
source_too_large(const workspace::Workspace& workspace,
                 const analysis::parse::LanguageRegistry& languages) {
    if (workspace.status().skipped_too_large == 0) {
        return nullptr;
    }
    std::vector<UnreadFile> out;
    for (const auto& [path, file] : workspace.skipped()) {
        if (file.kind != workspace::SkipKind::too_large) {
            continue;
        }
        if (const auto* language = source_language(languages, path, workspace.language(path))) {
            out.push_back({path, workspace::skip_reason(file), std::string(language->id())});
        }
    }
    return out.empty() ? nullptr : std::make_shared<const std::vector<UnreadFile>>(std::move(out));
}

std::shared_ptr<const std::vector<UnreadFile>>
source_unreadable(const workspace::Workspace& workspace,
                  const analysis::parse::LanguageRegistry& languages) {
    std::vector<UnreadFile> out;
    for (auto& [path, why] : workspace.unread()) {
        if (const auto name = path.rfind('/') + 1;
            path.compare(name, path.npos, ".gitignore") == 0) {
            // It may bring back what a rule above it leaves out, so not all of its directory is
            // known.
            path = name == 0 ? "./" : path.substr(0, name);
        }
        const bool directory = path.ends_with('/');
        const auto* language =
            directory ? nullptr : source_language(languages, path, workspace.language(path));
        if (language != nullptr) {
            out.push_back({std::move(path), std::move(why), std::string(language->id())});
        } else if (directory || known_by_its_text(languages, path, workspace.language(path))) {
            out.push_back({std::move(path), std::move(why)});
        }
    }
    return out.empty() ? nullptr : std::make_shared<const std::vector<UnreadFile>>(std::move(out));
}

bool says_unreadable(const IndexStatus& status, const workspace::Workspace& workspace,
                     const analysis::parse::LanguageRegistry& languages) {
    const auto now = source_unreadable(workspace, languages);
    return now == nullptr || status.unreadable == nullptr ? now == status.unreadable
                                                          : *now == *status.unreadable;
}

std::vector<UnreadKind> unread_kinds(const workspace::FileTable& files,
                                     std::span<const RecordPtr> indexed) {
    std::set<std::string_view> read;
    for (const auto& record : indexed) {
        read.insert(record->path);
    }
    std::map<std::string, std::size_t, std::less<>> counts;
    for (const auto& file : files.stored()) {
        if (read.contains(file.path)) {
            continue;
        }
        const std::string_view name =
            std::string_view(file.path).substr(file.path.rfind('/') + 1); // npos + 1 is 0
        const auto dot = name.rfind('.');
        ++counts[std::string(dot == std::string_view::npos || dot == 0 ? name : name.substr(dot))];
    }
    std::vector<UnreadKind> out;
    out.reserve(counts.size());
    for (const auto& [name, count] : counts) {
        out.push_back({name, count});
    }
    std::ranges::sort(out, {}, [](const UnreadKind& kind) {
        return std::tuple(-static_cast<std::ptrdiff_t>(kind.files), std::string_view(kind.name));
    });
    return out;
}

} // namespace ulsp::indexer
