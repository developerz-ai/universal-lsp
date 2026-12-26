#include "mcp/tools/rename_accessors.hpp"

#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/render/uses.hpp"
#include "index/accessor_uses.hpp"

#include <set>
#include <utility>

namespace ulsp::mcp::detail {
namespace {

constexpr std::size_t listed = 60;

} // namespace

std::string line_at(const std::string& text, std::uint32_t at) {
    const auto begin = at == 0 ? std::string::npos : text.rfind('\n', at - 1);
    const auto from = text.find_first_not_of(" \t", begin == std::string::npos ? 0 : begin + 1);
    constexpr std::size_t longest = 160;
    const auto line = std::string_view(text).substr(from, text.find('\n', at) - from);
    return core::one_line(std::string(core::utf8::head(line, longest)));
}

std::optional<std::vector<indexer::NameUse>>
accessors_to_edit(const indexer::IndexSnapshot& snap, const indexer::NameFamily& family,
                  const indexer::NameUses& uses, const Keep& keep, const TextOf& text) {
    std::vector<indexer::NameUse> out;
    const auto kept = [&](std::uint32_t file, std::uint32_t line) {
        return keep.covers(snap.files()[file]->path, line + 1);
    };
    for (const auto& site : indexer::family_accessors(snap, family)) {
        const auto* written = text(site.file);
        if (written == nullptr) {
            return std::nullopt;
        }
        if (!kept(site.file, site.line)) {
            out.push_back({.file = site.file,
                           .begin = site.begin,
                           .end = site.end,
                           .line = site.line,
                           .code = line_at(*written, site.begin)});
        }
    }
    // A name that an annotation gives stays when the symbol has another.
    std::set<std::string, std::less<>> given;
    for (const auto node : family.nodes) {
        for (auto& name : indexer::given_names(snap, snap.graph().ref(node).row)) {
            given.insert(std::move(name));
        }
    }
    for (const auto& use : uses.elsewhere) {
        const auto* written = text(use.file);
        if (written == nullptr) {
            return std::nullopt;
        }
        const auto spelled = std::string_view(*written).substr(use.begin, use.end - use.begin);
        if (!given.contains(spelled) && !kept(use.file, use.line)) {
            out.push_back(use);
        }
    }
    return out;
}

std::string accessor_lines(const indexer::IndexSnapshot& snap,
                           const std::vector<indexer::NameUse>& accessors,
                           std::string_view new_name) {
    if (accessors.empty()) {
        return {};
    }
    return "used from another language as an accessor, which is named after it (" +
           std::to_string(accessors.size()) + "):\n" + render::use_lines(snap, accessors, listed) +
           "fix: edit those lines to the accessor of " + std::string(new_name) +
           " in the same change, and list them in keep\n";
}

std::string accessor_reason(std::size_t count) {
    return std::to_string(count) + (count == 1 ? " use names" : " uses name") +
           " it by an accessor of another language";
}

} // namespace ulsp::mcp::detail
