#include "workspace/stored_names.hpp"

#include "engine/core/beneath.hpp"
#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::workspace::detail {

const StoredNames::Names* StoredNames::list(const std::filesystem::path& root,
                                            const std::string& dir) {
    const auto [at, first] = listed_.try_emplace(dir);
    if (first) {
        if (!root_) {
            auto opened = RootHandle::open(root);
            if (!opened) {
                return nullptr;
            }
            root_ = std::move(opened).value();
        }
        auto reader = DirReader::open(*root_, dir);
        if (!reader) {
            return nullptr;
        }
        Names names;
        for (;;) {
            auto entry = reader.value().next();
            if (!entry) {
                return nullptr; // half a listing denies nothing
            }
            auto& found = entry.value();
            if (!found) {
                break;
            }
            if (!found->unreadable_name) {
                names.insert(std::move(found->name));
            }
        }
        at->second = std::move(names);
    }
    const auto& names = at->second;
    return names ? &*names : nullptr;
}

core::Result<std::optional<PathInfo>> StoredNames::stat(const std::filesystem::path& root,
                                                        const std::string& path) {
    const std::filesystem::path relative = core::path_from_utf8(path);
    auto info = stat_path(root / relative);
    if (info && !core::stays_beneath(root, relative)) {
        return std::optional<PathInfo>(); // an error stays one: nobody could look
    }
    if (volumes_ignore_case && info && info.value()) {
        if (auto dir = denied_in(root, path)) {
            elsewhere_.insert(*std::move(dir));
            return std::optional<PathInfo>();
        }
    }
    return info;
}

std::optional<std::string> StoredNames::denied_in(const std::filesystem::path& root,
                                                  std::string_view path) {
    for (std::size_t begin = 0; begin < path.size();) {
        const auto end = std::min(path.find('/', begin), path.size());
        std::string dir(path.substr(0, begin));
        const Names* names = list(root, dir);
        if (names == nullptr) {
            return std::nullopt;
        }
        if (!names->contains(path.substr(begin, end - begin))) {
            return dir;
        }
        begin = end + 1;
    }
    return std::nullopt;
}

} // namespace ulsp::workspace::detail
