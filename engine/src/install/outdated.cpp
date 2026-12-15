#include "outdated.hpp"

#include "config_file.hpp"
#include "engine/update/verify.hpp"
#include "file_edit.hpp"
#include "install_record.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::install {

core::Result<bool> is_outdated(const ClientPlan& plan, const std::filesystem::path& dir) {
    const auto loaded = load_record(dir);
    if (!loaded) {
        return core::fail(loaded.error());
    }
    const std::vector<RecordEntry>& entries = loaded.value();
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto edit = std::ranges::find(plan.edits, entries[i].file, &FileEdit::file);
        if (edit == plan.edits.end()) {
            continue;
        }
        std::string before;
        if (entries[i].existed) {
            const auto original = read_config(dir / (std::to_string(i) + ".orig"));
            if (!original) {
                return core::fail(original.error());
            }
            if (const std::optional<ConfigFile>& saved = original.value()) {
                before = saved->bytes;
            }
        }
        const auto planned = apply_edit(*edit, before);
        if (!planned) {
            return core::fail(planned.error());
        }
        if (update::sha256_hex(planned.value()) != entries[i].installed_sha256) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::install
