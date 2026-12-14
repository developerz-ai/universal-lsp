// Applying one planned edit to a config's text, and recognising or removing the
// entry it wrote. Pure text operations. Private to engine/src/install.
#ifndef ULSP_ENGINE_SRC_INSTALL_FILE_EDIT_HPP
#define ULSP_ENGINE_SRC_INSTALL_FILE_EDIT_HPP

#include "engine/core/error.hpp"
#include "engine/install/clients.hpp"
#include "engine/update/verify.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace ulsp::install {

inline core::Result<std::string> apply_edit(const FileEdit& edit, std::string_view text) {
    if (const auto* json = std::get_if<JsonEdit>(&edit.edit)) {
        if (const auto* raw = std::get_if<RawJson>(&json->value)) {
            core::Result<bool> taken = has_member(text, json->path, json->name);
            if (taken && taken.value()) {
                return core::fail(core::ConfigError(
                    "install", "hooks." + json->name + " already lists hooks of your own",
                    "add the entry of packaging/agents/claude-code/hooks.json to that list by "
                    "hand (ulsp never rewrites a list it did not create)"));
            }
            return insert_member(text, json->path, json->name, *raw);
        }
        return insert_member(text, json->path, json->name, std::get<FlatObject>(json->value));
    }
    const auto& block = std::get<BlockEdit>(edit.edit);
    if (!block.conflict.empty() && !has_block(text, block.markers) &&
        text.find(block.conflict) != std::string_view::npos) {
        return core::fail(core::ConfigError(
            "install", "'" + block.conflict + "' is already configured",
            "it was not written by `ulsp install`; remove it by hand or leave it"));
    }
    return append_block(text, block.markers, block.body);
}

/// The ulsp entry in `text`, as it is spelled there; nullopt when absent.
inline core::Result<std::optional<std::string>> entry_text(const FileEdit& edit,
                                                           std::string_view text) {
    if (const auto* json = std::get_if<JsonEdit>(&edit.edit)) {
        return member_value(text, json->path, json->name);
    }
    const auto block = block_text(text, std::get<BlockEdit>(edit.edit).markers);
    return block ? std::optional<std::string>(*block) : std::nullopt;
}

inline std::string entry_digest(const FileEdit& edit, std::string_view entry) {
    return std::holds_alternative<JsonEdit>(edit.edit) ? value_digest(entry)
                                                       : update::sha256_hex(entry);
}

inline std::string entry_name(const FileEdit& edit) {
    const auto* json = std::get_if<JsonEdit>(&edit.edit);
    if (json == nullptr) {
        return "the ulsp block";
    }
    std::string name;
    for (const std::string& key : json->path) {
        name += key + ".";
    }
    return name + json->name;
}

enum class EntryOwner : std::uint8_t { absent, ours, other };

inline core::Result<EntryOwner> entry_owner(const FileEdit& edit, std::string_view text,
                                            std::string_view recorded_sha256) {
    const auto found = entry_text(edit, text);
    if (!found) {
        return core::fail(found.error());
    }
    const std::optional<std::string>& entry = found.value();
    if (!entry) {
        return EntryOwner::absent;
    }
    // Early records hold the digest of the hook's exact bytes.
    const std::string& now = *entry;
    return entry_digest(edit, now) == recorded_sha256 || update::sha256_hex(now) == recorded_sha256
               ? EntryOwner::ours
               : EntryOwner::other;
}

inline core::Result<std::string> remove_entry(const FileEdit& edit, std::string_view text,
                                              bool created_container) {
    const auto* json = std::get_if<JsonEdit>(&edit.edit);
    if (json == nullptr) {
        return remove_block(text, std::get<BlockEdit>(edit.edit).markers);
    }
    core::Result<std::string> out = remove_member(text, json->path, json->name);
    if (!out || !created_container || json->path.empty()) {
        return out;
    }
    core::Result<bool> empty = is_empty_object(out.value(), json->path);
    if (!empty || !empty.value()) {
        return out;
    }
    const std::span<const std::string> parent(json->path.data(), json->path.size() - 1);
    return remove_member(out.value(), parent, json->path.back());
}

inline core::Result<bool> container_exists(const FileEdit& edit, std::string_view text) {
    const auto* json = std::get_if<JsonEdit>(&edit.edit);
    if (json == nullptr || json->path.empty()) {
        return true;
    }
    const std::span<const std::string> parent(json->path.data(), json->path.size() - 1);
    return has_member(text, parent, json->path.back());
}

} // namespace ulsp::install

#endif // ULSP_ENGINE_SRC_INSTALL_FILE_EDIT_HPP
