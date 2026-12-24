#include "recorded.hpp"

#include "../index/index_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <memory>

namespace ulsp::test {
namespace {

using Paths = std::map<std::string, std::string>;

std::string scalar(const rpc::JsonValue& v) {
    if (v.is_string()) {
        return std::string(v.as_string());
    }
    const std::unique_ptr<char, decltype(&std::free)> text(
        yyjson_val_write(v.raw(), YYJSON_WRITE_NOFLAG, nullptr), &std::free);
    return text ? text.get() : "";
}

std::string key_of(const rpc::JsonValue& item, std::size_t place) {
    if (item.is_object()) {
        for (const std::string_view name : {"name", "code"}) {
            if (const auto v = item.field(name); v.present()) {
                return scalar(v);
            }
        }
        return std::to_string(place);
    }
    return item.is_string() ? std::string(item.as_string()) : std::to_string(place);
}

std::string_view last_name(std::string_view path) {
    const auto dot = path.rfind('.');
    std::string_view last = dot == std::string_view::npos ? path : path.substr(dot + 1);
    return last.substr(0, last.find('['));
}

void walk(const rpc::JsonValue& v, const std::string& path, Paths& out) {
    if (v.is_object()) {
        yyjson_obj_iter iter = yyjson_obj_iter_with(v.raw());
        for (yyjson_val* key = nullptr; (key = yyjson_obj_iter_next(&iter)) != nullptr;) {
            const std::string_view name(yyjson_get_str(key), yyjson_get_len(key));
            std::string child = path;
            child.append(path.empty() ? "" : ".").append(name);
            walk(v.field(name), child, out);
        }
        return;
    }
    if (v.is_array()) {
        const auto items = v.elements();
        for (std::size_t i = 0; i < items.size(); ++i) {
            std::string child = path;
            child.append("[").append(key_of(items[i], i)).append("]");
            if (items[i].is_string()) {
                out[child] = "listed";
                continue;
            }
            walk(items[i], child, out);
            if (last_name(path) == "operands") { // a command line gives them by place alone
                out[child + ".place"] = std::to_string(i);
            }
        }
        return;
    }
    out[path] = scalar(v);
}

/// Words for a reader: free to change.
bool wording(std::string_view path) {
    // An example's text has dots of its own.
    if (path.find(".examples[") != std::string_view::npos) {
        return true;
    }
    constexpr std::array<std::string_view, 5> words{"description", "help", "summary", "usage",
                                                    "meaning"};
    return std::ranges::find(words, last_name(path)) != words.end();
}

/// The numbers a text says are a default: 4, 5 and 8 of "Files; default 4, 5 or 8 by
/// size". Where the schema has no one value to give, this is where a caller reads it.
std::string default_in(std::string_view text) {
    std::string out;
    for (auto at = text.find("efault"); at != std::string_view::npos;
         at = text.find("efault", at + 1)) {
        const auto clause = text.substr(at, text.find_first_of(";)", at) - at);
        for (std::size_t i = 0; i < clause.size(); ++i) {
            const bool digit = std::isdigit(static_cast<unsigned char>(clause[i])) != 0;
            const bool follows =
                i != 0 && std::isdigit(static_cast<unsigned char>(clause[i - 1])) != 0;
            if (digit) {
                out += (follows || out.empty() ? "" : ", ") + std::string(1, clause[i]);
            }
        }
    }
    return out;
}

/// A limit that now lets more through, a demand that is dropped.
bool wider(std::string_view path, const std::string& was, const std::string& is) {
    const auto number = [](const std::string& s) { return std::strtoll(s.c_str(), nullptr, 10); };
    const auto name = last_name(path);
    if (name == "maximum" || name == "maxLength" || name == "maxItems" || name == "max") {
        return number(is) > number(was);
    }
    if (name == "required") {
        return was == "true" && is == "false";
    }
    return (name == "minimum" || name == "min") && number(is) < number(was);
}

bool has_under(const Paths& all, const std::string& prefix) {
    const auto it = all.lower_bound(prefix);
    return it != all.end() && it->first.starts_with(prefix);
}

/// `path`, not there before, demands something of a caller who was fine without it.
bool demands_more(const Paths& before, const std::string& path, const std::string& value) {
    if (const auto at = path.rfind(".required["); at != std::string::npos) {
        return has_under(before, path.substr(0, at) + ".");
    }
    if (path.ends_with(".required") && value == "true") {
        const auto item = path.rfind('['); // commands[x].flags[--y].required
        return item != std::string::npos &&
               has_under(before, path.substr(0, path.rfind('.', item)) + ".");
    }
    return false;
}

/// `path`, not there before, refuses a value that an argument there before took.
bool narrows(const Paths& before, const std::string& path) {
    for (const std::string list : {".enum[", ".choices["}) {
        if (const auto at = path.find(list); at != std::string::npos) {
            const std::string argument = path.substr(0, at);
            return has_under(before, argument + ".") && !has_under(before, argument + list);
        }
    }
    constexpr std::array<std::string_view, 9> limits{"maximum",   "minimum",  "maxLength",
                                                     "minLength", "maxItems", "minItems",
                                                     "pattern",   "max",      "min"};
    return std::ranges::find(limits, last_name(path)) != limits.end() &&
           has_under(before, path.substr(0, path.rfind('.') + 1));
}

/// What a reader of the text `was` is told otherwise by `is`; "" when nothing.
std::string misled(const std::string& path, const std::string& was, const std::string& is) {
    if (last_name(path) == "exit_1") {
        return was.empty() && !is.empty() ? "now exits 1: " + path + ": " + is : "";
    }
    const std::string before = default_in(was);
    const std::string now = default_in(is);
    return before.empty() || before == now ? ""
                                           : "changed: the default in " + path + " was " + before +
                                                 ", is " + (now.empty() ? "not said" : now);
}

} // namespace

std::map<std::string, std::string> flatten(const rpc::JsonValue& json) {
    Paths out;
    walk(json, "", out);
    return out;
}

std::vector<std::string> broken(std::string_view recorded, std::string_view now) {
    const Paths before = flatten(rpc::JsonDoc::parse(recorded).root());
    const Paths after = flatten(rpc::JsonDoc::parse(now).root());
    std::vector<std::string> out;
    for (const auto& [path, was] : before) {
        const auto it = after.find(path);
        if (wording(path) || last_name(path) == "exit_1") {
            const auto line = it == after.end() ? "" : misled(path, was, it->second);
            if (!line.empty()) {
                out.push_back(line);
            }
            continue;
        }
        if (it == after.end()) {
            out.push_back("gone: " + path + (was == "listed" ? "" : " = " + was));
        } else if (it->second != was && !wider(path, was, it->second)) {
            out.push_back("changed: " + path + " was " + was + ", is " + it->second);
        }
    }
    for (const auto& [path, value] : after) {
        if (!before.contains(path) && demands_more(before, path, value)) {
            out.push_back("now required: " + path);
        } else if (!before.contains(path) && narrows(before, path)) {
            out.push_back("now limited: " + path +
                          (value == "listed" ? std::string() : " = " + value));
        }
    }
    return out;
}

void expect_recorded(const std::filesystem::path& file, std::string_view now) {
    std::error_code ec;
    const std::string before = std::filesystem::exists(file, ec) ? slurp(file) : "";
    std::string lines;
    for (const auto& line : before.empty() ? std::vector<std::string>{} : broken(before, now)) {
        lines += "  " + line + "\n";
    }
    if (!lines.empty()) {
        ADD_FAILURE() << "this breaks what docs/engine/stability.md promises until the next "
                         "major version:\n"
                      << lines
                      << "Keep the old name working. For a new major version: a row in "
                         "stability.md's migration table, then delete "
                      << file << " and run `bin/dev golden contract`.";
        return;
    }
    // Two spaces a level, so that a new name is a line of its own in a diff.
    const auto doc = rpc::JsonDoc::parse(now);
    const std::unique_ptr<char, decltype(&std::free)> pretty(
        yyjson_val_write(doc.root().raw(), YYJSON_WRITE_PRETTY_TWO_SPACES, nullptr), &std::free);
    ASSERT_NE(pretty, nullptr);
    const std::string text = std::string(pretty.get()) + "\n";
    if (std::getenv("ULSP_UPDATE_GOLDEN") != nullptr) { // NOLINT(concurrency-mt-unsafe)
        spit(file, text);
        return;
    }
    EXPECT_EQ(text, before) << "only additions or wording: take them in with "
                               "`bin/dev golden contract`";
}

} // namespace ulsp::test
