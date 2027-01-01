#include "engine/render/text_frame.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/unread_files.hpp"

#include <algorithm>
#include <array>

namespace ulsp::render {

Call Call::with(std::string_view name, std::string json) const {
    Call out = *this;
    const auto it =
        std::ranges::find(out.arguments, name, &std::pair<std::string, std::string>::first);
    if (it != out.arguments.end()) {
        it->second = std::move(json);
    } else {
        out.arguments.emplace_back(name, std::move(json));
    }
    return out;
}

Call Call::without(std::string_view name) const {
    Call out = *this;
    std::erase_if(out.arguments, [&](const auto& argument) { return argument.first == name; });
    return out;
}

std::string to_string(const Call& call) {
    std::string out = call.tool + " {";
    std::string_view separator;
    for (const auto& [name, json] : call.arguments) {
        out.append(separator).append(quote(name)).append(":").append(json);
        separator = ",";
    }
    return out + "}";
}

std::string freshness(const indexer::IndexStatus& status) {
    std::string out = "epoch " + std::to_string(status.epoch) + " · pending " +
                      std::to_string(status.pending) + " files";
    if (!status.reconciled) {
        out += " · not reconciled with the disk yet";
    }
    if (const std::size_t n = status.left_out == nullptr ? 0 : status.left_out->source(); n != 0) {
        out += " · " + std::to_string(n) + " tracked source files left out, see status";
    }
    if (status.unreadable != nullptr) {
        out += " · " + core::counted(status.unreadable->size(), "path") +
               " could not be read, see status";
    }
    return out;
}

void qualify(Frame& frame, const indexer::IndexStatus& index, std::string_view cut) {
    if ((index.whole() && cut.empty()) || frame.status == "error") {
        return;
    }
    if (!cut.empty()) {
        frame.summary += " (cut short: " + std::string(cut) + ")";
    } else {
        frame.summary += index.reconciled
                             ? " (" + core::counted(index.pending, "file") + " not indexed yet)"
                             : " (not reconciled with the disk yet)";
    }
    if (frame.status == "ok" || frame.status == "not_found" || frame.status == "partial") {
        frame.status = "partial";
        frame.retry_after_s = 1;
    }
    const Call settle{"settle", {}};
    std::erase(frame.next, settle);
    frame.next.insert(frame.next.begin(), settle);
}

std::string render(const Frame& frame, const CallWriter& written) {
    std::string out =
        "status: " + frame.status + "\nsummary: " + core::one_line(frame.summary) + "\n";
    if (!frame.freshness.empty()) {
        out += "index: " + frame.freshness + "\n";
    }
    if (!frame.root.empty()) {
        out += "root: " + frame.root + "\n";
    }
    if (!frame.problem.empty()) {
        out += "problem: " + core::one_line(frame.problem) + "\n";
    }
    if (frame.retry_after_s) {
        out += "retry_after: " + std::to_string(*frame.retry_after_s) + "s\n";
    }
    if (!frame.body.empty()) {
        out += "\n" + frame.body;
        if (!frame.body.ends_with('\n')) {
            out += '\n';
        }
    }
    // What does not fit is cut from the body, never from here: the way to the rest of an
    // answer is worth more than its last lines. A call stands whole or not at all.
    std::string next;
    for (const auto& call : frame.next) {
        const std::string way = written(call);
        const std::string line = "next: " + core::one_line(way) + "\n";
        if (!way.empty() && next.size() + line.size() < frame.cap / 2) {
            next += line;
        }
    }
    if (next.empty()) {
        return enforce_cap(std::move(out), frame.cap);
    }
    return enforce_cap(std::move(out), frame.cap - next.size() - 1) + "\n" + next;
}

std::string quote(std::string_view text) {
    static constexpr std::array<char, 16> hex{'0', '1', '2', '3', '4', '5', '6', '7',
                                              '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    std::string out = "\"";
    for (const char c : core::utf8::repaired(text)) { // a name is what its file has: any bytes
        const auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\t') {
            out += "\\t";
        } else if (byte < 0x20U) {
            out += "\\u00";
            out += hex.at(byte >> 4U);
            out += hex.at(byte & 0xFU);
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string quote(const std::vector<std::string>& texts) {
    std::string out = "[";
    for (const auto& text : texts) {
        out += (out.size() == 1 ? "" : ",") + quote(text);
    }
    return out + "]";
}

} // namespace ulsp::render
