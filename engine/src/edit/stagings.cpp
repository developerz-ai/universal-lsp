#include "edit/stagings.hpp"

#include "engine/core/beneath.hpp"
#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/edit/move_files.hpp"
#include "staged_file_posix.hpp"
#include "staged_file_win.hpp"
#include "workspace/read_text.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <system_error>

namespace ulsp::edit {

namespace fs = std::filesystem;

bool is_staging(const std::filesystem::path& name) {
    return core::path_to_utf8(name).starts_with(detail::staging_prefix);
}

namespace detail {
namespace {

constexpr std::size_t digits_of_a_text = 16;

std::string digits_of(std::string_view text) {
    std::array<char, digits_of_a_text> digits{};
    auto* const end = digits.data() + digits.size();
    auto* const written = std::to_chars(digits.data(), end, core::hash64(text), 16).ptr;
    return std::string(static_cast<std::size_t>(end - written), '0') +
           std::string(digits.data(), written);
}

/// The name of `staging` behind what all have.
std::string own_name(const fs::path& staging) {
    return core::path_to_utf8(staging.filename()).substr(std::string_view(staging_prefix).size());
}

/// Whether `name` begins with the digits of two texts, each with its dash.
bool has_two_texts(std::string_view name) {
    constexpr auto one = digits_of_a_text + 1;
    return name.size() > 2 * one && name[one - 1] == '-' && name[2 * one - 1] == '-';
}

/// What written_tag() said.
struct Written {
    std::string before;
    std::string after;
    long process = 0;
};

std::optional<Written> written_in(const fs::path& staging) {
    constexpr auto one = digits_of_a_text + 1;
    const auto all = own_name(staging);
    const auto name = std::string_view(all);
    if (!name.starts_with('w') || !has_two_texts(name.substr(1)) || name[1 + 2 * one] != 'p') {
        return std::nullopt;
    }
    Written out{std::string(name.substr(1, digits_of_a_text)),
                std::string(name.substr(1 + one, digits_of_a_text)), 0};
    const auto process = name.substr(2 + 2 * one);
    const auto read = std::from_chars(process.data(), process.data() + process.size(), out.process);
    return read.ec == std::errc{} && out.process > 0 ? std::optional(std::move(out)) : std::nullopt;
}

void remove_with(const fs::path& staging, const std::vector<fs::path>& held) {
    std::error_code ignored; // it stays, as it did
    for (const auto& file : held) {
        fs::remove(file, ignored);
    }
    fs::remove(staging, ignored);
}

/// The text of a file that nobody but us can have put there; nullopt: it is something else.
std::optional<std::string> held_text(const fs::path& file) {
    try {
        return kind_of(file) == fs::file_type::regular ? workspace::read_text_if_exists(file)
                                                       : std::nullopt;
    } catch (const core::Error&) { // it cannot be read, so it is not known
        return std::nullopt;
    }
}

} // namespace

fs::file_type kind_of(const fs::path& path) {
    std::error_code ec;
    return fs::symlink_status(path, ec).type();
}

std::vector<fs::path> entries_of(const fs::path& dir) {
    std::vector<fs::path> out;
    std::error_code ec;
    for (fs::directory_iterator each(dir, ec), end; !ec && each != end; each.increment(ec)) {
        out.push_back(each->path());
    }
    return out;
}

std::vector<fs::path> stagings_in(const fs::path& dir) {
    auto out = entries_of(dir);
    std::erase_if(out, [](const fs::path& path) {
        return !is_staging(path.filename()) || kind_of(path) != fs::file_type::directory;
    });
    return out;
}

std::string aside_tag(std::string_view old, std::string_view kept) {
    return digits_of(old) + "-" + digits_of(kept) + "-";
}

std::string aside_tag_in(const fs::path& staging) {
    auto name = own_name(staging);
    return has_two_texts(name) ? name : std::string{};
}

std::string written_tag(std::string_view before, std::string_view after) {
    return "w" + aside_tag(before, after) + "p" + std::to_string(own_process()) + "-";
}

bool clear_written(const fs::path& staging) {
    const auto of = written_in(staging);
    if (!of || runs(of->process)) {
        return false;
    }
    const auto held = entries_of(staging);
    const bool known = std::ranges::all_of(held, [&](const fs::path& file) {
        const auto text = held_text(file);
        const auto digits = text ? digits_of(*text) : std::string{};
        return text && (digits == of->before || digits == of->after);
    });
    if (known) {
        remove_with(staging, held);
    }
    return known;
}

void clear_staged(const fs::path& root,
                  const std::map<fs::path, std::vector<std::string_view>>& known) {
    for (const auto& [dir, texts] : known) {
        if (!core::stays_beneath(root, (dir / "x").lexically_relative(root))) {
            continue;
        }
        for (const auto& staging : stagings_in(dir)) {
            const auto of = written_in(staging);
            const bool at_work = of && of->process != own_process() && runs(of->process);
            if (at_work || !aside_tag_in(staging).empty() || clear_written(staging)) {
                continue;
            }
            const auto held = entries_of(staging);
            const bool ours = std::ranges::all_of(held, [&](const fs::path& file) {
                // Under `replaced_name` it may be all that is left of the file it was.
                const auto text = file.filename() == replaced_name ? std::nullopt : held_text(file);
                return text && std::ranges::any_of(texts, [&](std::string_view each) {
                           return each.starts_with(*text);
                       });
            });
            if (ours) {
                remove_with(staging, held);
            }
        }
    }
}

} // namespace detail

std::vector<fs::path> clear_stopped(const fs::path& root, std::span<const fs::path> stagings) {
    std::vector<fs::path> out;
    for (const auto& staging : stagings) {
        const auto of = detail::written_in(staging);
        if (detail::kind_of(staging) != fs::file_type::directory ||
            !core::stays_beneath(root, staging.lexically_relative(root)) ||
            (of && detail::runs(of->process)) || detail::clear_written(staging)) {
            continue;
        }
        out.push_back(staging);
    }
    return out;
}

} // namespace ulsp::edit
