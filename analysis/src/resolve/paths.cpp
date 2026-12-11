#include "paths.hpp"

#include "analysis/resolve/types.hpp"
#include "file_set.hpp"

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

std::vector<std::string> file_stems(std::string_view path) {
    std::vector<std::string> stems;
    auto slash = path.find('/');
    while (slash != std::string_view::npos) {
        stems.emplace_back(path.substr(0, slash));
        path.remove_prefix(slash + 1);
        slash = path.find('/');
    }
    return stems;
}

std::vector<std::string> import_stems(std::string_view spec) {
    std::vector<std::string> stems;
    std::size_t start = 0;
    while (start < spec.size()) {
        auto dot = spec.find('.', start);
        if (dot == std::string_view::npos) {
            stems.emplace_back(spec.substr(start));
            break;
        }
        stems.emplace_back(spec.substr(start, dot - start));
        start = dot + 1;
    }
    return stems;
}

std::vector<FileId> zeitwerk_files(std::string_view constant, const FileSet& files) {
    std::vector<FileId> out;
    // Zeitwerk maps `Foo::Bar` to `foo/bar.rb`
    std::string path;
    for (char c : constant) {
        if (c == ':') {
            path += '/';
        } else if (c >= 'A' && c <= 'Z') {
            path += static_cast<char>(c - 'A' + 'a');
        } else {
            path += c;
        }
    }
    path += ".rb";
    if (auto id = files.find(path)) {
        out.push_back(*id);
    }
    return out;
}

} // namespace ulsp::analysis::resolve::paths
