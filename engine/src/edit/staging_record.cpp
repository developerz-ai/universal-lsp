#include "edit/staging_record.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "process_start.hpp"
#include "staged_swap.hpp"

#include <array>
#include <charconv>
#include <cstddef>
#include <mutex>
#include <set>
#include <system_error>
#include <utility>

namespace ulsp::edit::detail {
namespace {

constexpr std::size_t digits_of_a_text = 16;
constexpr std::size_t digits_of_a_name = 8; // Windows has no room for more in the path
constexpr std::size_t digits_of_a_start = 8;

std::string digits_of(std::string_view text) {
    std::array<char, digits_of_a_text> digits{};
    auto* const end = digits.data() + digits.size();
    auto* const written = std::to_chars(digits.data(), end, core::hash64(text), 16).ptr;
    return std::string(static_cast<std::size_t>(end - written), '0') +
           std::string(digits.data(), written);
}

std::string digits_of_name(const fs::path& name) {
    return digits_of(core::path_to_utf8(name)).substr(digits_of_a_text - digits_of_a_name);
}

/// Of the way from one file to another, which is the same from whatever root they are reached.
std::string digits_of_way(const fs::path& from, const fs::path& now) {
    return digits_of_name(now.lexically_relative(from.parent_path()));
}

/// Empty: it is not known.
std::string digits_of_start(long process) {
    const auto start = start_of(process);
    return start.empty() ? start : digits_of(start).substr(digits_of_a_text - digits_of_a_start);
}

/// Takes `size` hexadecimal digits and their dash off `name`; empty: it does not begin so.
std::string take_digits(std::string_view& name, std::size_t size) {
    if (name.size() <= size || name[size] != '-' ||
        name.substr(0, size).find_first_not_of("0123456789abcdef") != std::string_view::npos) {
        return {};
    }
    std::string out(name.substr(0, size));
    name.remove_prefix(size + 1);
    return out;
}

struct Names {
    std::mutex mutex; // calls of several threads stage at once
    std::set<std::string> all;
};

Names& in_hand() {
    static Names names;
    return names;
}

} // namespace

bool StagingRecord::was(std::string_view text) const {
    return digits_of(text) == before;
}

bool StagingRecord::becomes(std::string_view text) const {
    return digits_of(text) == after;
}

bool StagingRecord::names(const fs::path& file) const {
    return digits_of_name(file.filename()) == name;
}

bool StagingRecord::leads(const fs::path& at, const fs::path& other) const {
    return digits_of_way(at, other) == to;
}

std::string staging_tag(Staged what, std::string_view before, std::string_view after,
                        const fs::path& file, const fs::path& other) {
    const auto start = digits_of_start(own_process());
    return static_cast<char>(what) + digits_of(before) + "-" + digits_of(after) + "-" +
           digits_of_name(file.filename()) + "-" +
           (what != Staged::written ? digits_of_way(file, other) + "-" : std::string{}) + "p" +
           std::to_string(own_process()) + (start.empty() ? "" : ".") + start + "-";
}

std::optional<StagingRecord> record_of(const fs::path& staging) {
    const auto all = core::path_to_utf8(staging.filename());
    std::string_view name = all;
    if (!name.starts_with(staging_prefix)) {
        return std::nullopt;
    }
    name.remove_prefix(std::string_view(staging_prefix).size());
    StagingRecord out;
    for (const auto what : {Staged::written, Staged::made, Staged::old}) {
        if (!name.starts_with(static_cast<char>(what))) {
            continue;
        }
        name.remove_prefix(1);
        out.what = what;
        out.before = take_digits(name, digits_of_a_text);
        out.after = take_digits(name, digits_of_a_text);
        out.name = take_digits(name, digits_of_a_name);
        if (what != Staged::written) {
            out.to = take_digits(name, digits_of_a_name);
        }
        if (out.before.empty() || out.after.empty() || out.name.empty() ||
            (what != Staged::written && out.to.empty()) || !name.starts_with('p')) {
            return std::nullopt;
        }
        name.remove_prefix(1);
        const auto* const end = name.data() + name.size();
        const auto read = std::from_chars(name.data(), end, out.process);
        if (read.ec != std::errc{} || read.ptr == end || out.process <= 0) {
            return std::nullopt;
        }
        const char next = *read.ptr;
        name.remove_prefix(static_cast<std::size_t>(read.ptr - name.data()) + 1);
        if (next == '.') {
            out.start = take_digits(name, digits_of_a_start);
        }
        const bool whole = next == '-' || !out.start.empty();
        return whole ? std::optional(std::move(out)) : std::nullopt;
    }
    return std::nullopt;
}

InHand::InHand(std::string staging) : name_(std::move(staging)) {
    auto& names = in_hand();
    const std::scoped_lock lock(names.mutex);
    names.all.insert(name_);
}

InHand::~InHand() {
    auto& names = in_hand();
    const std::scoped_lock lock(names.mutex);
    names.all.erase(name_);
}

bool at_work(const fs::path& staging, const StagingRecord& of) {
    if (of.process != own_process()) {
        const auto start = of.start.empty() ? std::string{} : digits_of_start(of.process);
        return runs(of.process) && (start.empty() || start == of.start);
    }
    auto& names = in_hand();
    const std::scoped_lock lock(names.mutex);
    return names.all.contains(core::path_to_utf8(staging.filename()));
}

} // namespace ulsp::edit::detail
