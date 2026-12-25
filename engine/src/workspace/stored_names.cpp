#include "workspace/stored_names.hpp"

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
            if (!entry.value()) {
                break;
            }
            names.insert(std::move(entry.value()->name));
        }
        at->second = std::move(names);
    }
    return at->second ? &*at->second : nullptr;
}

bool StoredNames::spell(const std::filesystem::path& root, std::string_view path) {
    for (std::size_t begin = 0; begin < path.size();) {
        const auto end = std::min(path.find('/', begin), path.size());
        const Names* names = list(root, std::string(path.substr(0, begin)));
        if (names == nullptr) {
            return true;
        }
        if (!names->contains(path.substr(begin, end - begin))) {
            return false;
        }
        begin = end + 1;
    }
    return true;
}

} // namespace ulsp::workspace::detail
