#include "paths.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::resolve::paths {

std::string_view dirname(std::string_view path) noexcept {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? std::string_view{} : path.substr(0, slash);
}

std::string_view basename(std::string_view path) noexcept {
    const auto slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string_view stem(std::string_view path) noexcept {
    const auto base = basename(path);
    const auto dot = base.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? base : base.substr(0, dot);
}

std::string_view extension(std::string_view path) noexcept {
    const auto base = basename(path);
    const auto dot = base.rfind('.');
    return dot == std::string_view::npos || dot == 0 ? std::string_view{} : base.substr(dot);
}

std::string_view without_extension(std::string_view path) noexcept {
    return path.substr(0, path.size() - extension(path).size());
}

bool within(std::string_view path, std::string_view dir) noexcept {
    return dir.empty() || (path.starts_with(dir) && path.substr(dir.size()).starts_with('/'));
}

std::optional<std::string> join(std::string_view dir, std::string_view rel) {
    std::vector<std::string_view> parts;
    auto push = [&parts](std::string_view text) {
        while (!text.empty()) {
            const auto slash = text.find('/');
            const auto seg = text.substr(0, slash);
            text = slash == std::string_view::npos ? std::string_view{} : text.substr(slash + 1);
            if (seg.empty() || seg == ".") {
                continue;
            }
            if (seg == "..") {
                if (parts.empty()) {
                    return false;
                }
                parts.pop_back();
                continue;
            }
            parts.push_back(seg);
        }
        return true;
    };
    if (!push(rel.starts_with('/') ? std::string_view{} : dir) || !push(rel)) {
        return std::nullopt;
    }
    std::string out;
    for (const auto seg : parts) {
        if (!out.empty()) {
            out += '/';
        }
        out.append(seg);
    }
    return out;
}

bool c_header(std::string_view path) noexcept {
    const auto ext = extension(path);
    // Match the language registry's case-insensitive extension dispatch.
    const auto same_letter = [](char actual, char lower) {
        return actual == lower || (actual >= 'A' && actual <= 'Z' && actual - 'A' + 'a' == lower);
    };
    for (const std::string_view h : {".h", ".hh", ".hpp", ".hxx", ".h++", ".inl", ".ipp", ".tpp"}) {
        if (std::ranges::equal(ext, h, same_letter)) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::analysis::resolve::paths
