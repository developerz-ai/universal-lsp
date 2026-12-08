#include "engine/render/text_frame.hpp"

#include <array>

namespace ulsp::render {

std::string freshness(const indexer::IndexStatus& status) {
    std::string out = "epoch " + std::to_string(status.epoch) + " · pending " +
                      std::to_string(status.pending.size()) + " files";
    if (!status.reconciled) {
        out += " · not reconciled with the disk yet";
    }
    return out;
}

std::string render(const Frame& frame) {
    std::string out = "status: " + frame.status + "\nsummary: " + frame.summary + "\n";
    if (!frame.freshness.empty()) {
        out += "index: " + frame.freshness + "\n";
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
    if (!frame.next.empty()) {
        out += "\n";
        for (const auto& n : frame.next) {
            out += "next: " + n + "\n";
        }
    }
    return enforce_cap(std::move(out), frame.cap);
}

std::string quote(std::string_view text) {
    static constexpr std::array<char, 16> hex{'0', '1', '2', '3', '4', '5', '6', '7',
                                              '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    std::string out = "\"";
    for (const char c : text) {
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

} // namespace ulsp::render
