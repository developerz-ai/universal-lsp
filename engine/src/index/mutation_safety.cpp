#include "index/mutation_safety.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/utf8.hpp"
#include "engine/index/reference_sites.hpp"
#include "index/file_text.hpp"

#include <cstdint>
#include <deque>
#include <unordered_set>

namespace ulsp::indexer {
namespace {

using analysis::index::Row;

bool stopped(const NameScan& scan) {
    return scan.stop.stop_requested() || (scan.expired && scan.expired());
}

bool same_package(const MutationDefinition& from, const analysis::extract::FileFacts& facts,
                  std::string_view path) {
    return from.facts.package == facts.package && core::path_from_utf8(from.path).parent_path() ==
                                                      core::path_from_utf8(path).parent_path();
}

std::optional<MutationBlocker> go_destination(const IndexSnapshot& snap, Row row,
                                              const MutationDefinition& from,
                                              std::string_view destination, const NameScan& scan) {
    using analysis::extract::kNone;
    const auto& t = snap.symbols();
    if (from.facts.defs.parent[from.def] == kNone &&
        from.facts.defs.kind[from.def] == analysis::extract::DefKind::function &&
        destination == "init") {
        return MutationBlocker{"destination would create a Go initialization hook",
                               std::string(from.path),
                               from.facts.defs.name_range[from.def].start_line + 1};
    }
    if (from.facts.defs.parent[from.def] == kNone && destination != "_") {
        for (const auto candidate : snap.exact(destination)) {
            if (candidate == row) {
                continue;
            }
            const auto& rec = *snap.files()[snap.row_file(candidate)];
            if (rec.language() != "go") {
                continue;
            }
            const auto& facts = rec.extracted->facts();
            if (facts.defs.parent[snap.row_def(candidate)] == kNone &&
                same_package(from, facts, rec.path)) {
                return MutationBlocker{"destination already declared in the Go package", rec.path,
                                       facts.defs.name_range[snap.row_def(candidate)].start_line +
                                           1};
            }
        }
    }
    const auto exported = [](std::string_view name) {
        if (name.empty()) {
            return false;
        }
        const auto sequence = core::utf8::decode(name, 0);
        if (!sequence.valid) {
            return false;
        }
        const auto lead = static_cast<std::uint8_t>(name.front());
        auto point = static_cast<std::uint32_t>(lead);
        if (sequence.bytes > 1) {
            point &= (1U << (7U - sequence.bytes)) - 1U;
            for (std::uint32_t i = 1; i < sequence.bytes; ++i) {
                point = (point << 6U) | (static_cast<std::uint8_t>(name[i]) & 0x3FU);
            }
        }
        // Unicode 15.0 Lu, the uppercase-letter category used by Go 1.23.
        // Generated from Python unicodedata.category, compressed as first, last, stride.
        static constexpr std::uint32_t uppercase[][3] = {
            {0x41, 0x5A, 1},          {0xC0, 0xD6, 1},         {0xD8, 0xDE, 1},
            {0x100, 0x136, 2},        {0x139, 0x147, 2},       {0x14A, 0x178, 2},
            {0x179, 0x17D, 2},        {0x181, 0x182, 1},       {0x184, 0x186, 2},
            {0x187, 0x189, 2},        {0x18A, 0x18B, 1},       {0x18E, 0x191, 1},
            {0x193, 0x194, 1},        {0x196, 0x198, 1},       {0x19C, 0x19D, 1},
            {0x19F, 0x1A0, 1},        {0x1A2, 0x1A6, 2},       {0x1A7, 0x1A9, 2},
            {0x1AC, 0x1AE, 2},        {0x1AF, 0x1B1, 2},       {0x1B2, 0x1B3, 1},
            {0x1B5, 0x1B7, 2},        {0x1B8, 0x1BC, 4},       {0x1C4, 0x1CD, 3},
            {0x1CF, 0x1DB, 2},        {0x1DE, 0x1EE, 2},       {0x1F1, 0x1F4, 3},
            {0x1F6, 0x1F8, 1},        {0x1FA, 0x232, 2},       {0x23A, 0x23B, 1},
            {0x23D, 0x23E, 1},        {0x241, 0x243, 2},       {0x244, 0x246, 1},
            {0x248, 0x24E, 2},        {0x370, 0x372, 2},       {0x376, 0x37F, 9},
            {0x386, 0x388, 2},        {0x389, 0x38A, 1},       {0x38C, 0x38E, 2},
            {0x38F, 0x391, 2},        {0x392, 0x3A1, 1},       {0x3A3, 0x3AB, 1},
            {0x3CF, 0x3D2, 3},        {0x3D3, 0x3D4, 1},       {0x3D8, 0x3EE, 2},
            {0x3F4, 0x3F7, 3},        {0x3F9, 0x3FA, 1},       {0x3FD, 0x42F, 1},
            {0x460, 0x480, 2},        {0x48A, 0x4C0, 2},       {0x4C1, 0x4CD, 2},
            {0x4D0, 0x52E, 2},        {0x531, 0x556, 1},       {0x10A0, 0x10C5, 1},
            {0x10C7, 0x10CD, 6},      {0x13A0, 0x13F5, 1},     {0x1C90, 0x1CBA, 1},
            {0x1CBD, 0x1CBF, 1},      {0x1E00, 0x1E94, 2},     {0x1E9E, 0x1EFE, 2},
            {0x1F08, 0x1F0F, 1},      {0x1F18, 0x1F1D, 1},     {0x1F28, 0x1F2F, 1},
            {0x1F38, 0x1F3F, 1},      {0x1F48, 0x1F4D, 1},     {0x1F59, 0x1F5F, 2},
            {0x1F68, 0x1F6F, 1},      {0x1FB8, 0x1FBB, 1},     {0x1FC8, 0x1FCB, 1},
            {0x1FD8, 0x1FDB, 1},      {0x1FE8, 0x1FEC, 1},     {0x1FF8, 0x1FFB, 1},
            {0x2102, 0x2107, 5},      {0x210B, 0x210D, 1},     {0x2110, 0x2112, 1},
            {0x2115, 0x2119, 4},      {0x211A, 0x211D, 1},     {0x2124, 0x212A, 2},
            {0x212B, 0x212D, 1},      {0x2130, 0x2133, 1},     {0x213E, 0x213F, 1},
            {0x2145, 0x2183, 62},     {0x2C00, 0x2C2F, 1},     {0x2C60, 0x2C62, 2},
            {0x2C63, 0x2C64, 1},      {0x2C67, 0x2C6D, 2},     {0x2C6E, 0x2C70, 1},
            {0x2C72, 0x2C75, 3},      {0x2C7E, 0x2C80, 1},     {0x2C82, 0x2CE2, 2},
            {0x2CEB, 0x2CED, 2},      {0x2CF2, 0xA640, 31054}, {0xA642, 0xA66C, 2},
            {0xA680, 0xA69A, 2},      {0xA722, 0xA72E, 2},     {0xA732, 0xA76E, 2},
            {0xA779, 0xA77D, 2},      {0xA77E, 0xA786, 2},     {0xA78B, 0xA78D, 2},
            {0xA790, 0xA792, 2},      {0xA796, 0xA7AA, 2},     {0xA7AB, 0xA7AE, 1},
            {0xA7B0, 0xA7B4, 1},      {0xA7B6, 0xA7C4, 2},     {0xA7C5, 0xA7C7, 1},
            {0xA7C9, 0xA7D0, 7},      {0xA7D6, 0xA7D8, 2},     {0xA7F5, 0xFF21, 22316},
            {0xFF22, 0xFF3A, 1},      {0x10400, 0x10427, 1},   {0x104B0, 0x104D3, 1},
            {0x10570, 0x1057A, 1},    {0x1057C, 0x1058A, 1},   {0x1058C, 0x10592, 1},
            {0x10594, 0x10595, 1},    {0x10C80, 0x10CB2, 1},   {0x118A0, 0x118BF, 1},
            {0x16E40, 0x16E5F, 1},    {0x1D400, 0x1D419, 1},   {0x1D434, 0x1D44D, 1},
            {0x1D468, 0x1D481, 1},    {0x1D49C, 0x1D49E, 2},   {0x1D49F, 0x1D4A5, 3},
            {0x1D4A6, 0x1D4A9, 3},    {0x1D4AA, 0x1D4AC, 1},   {0x1D4AE, 0x1D4B5, 1},
            {0x1D4D0, 0x1D4E9, 1},    {0x1D504, 0x1D505, 1},   {0x1D507, 0x1D50A, 1},
            {0x1D50D, 0x1D514, 1},    {0x1D516, 0x1D51C, 1},   {0x1D538, 0x1D539, 1},
            {0x1D53B, 0x1D53E, 1},    {0x1D540, 0x1D544, 1},   {0x1D546, 0x1D54A, 4},
            {0x1D54B, 0x1D550, 1},    {0x1D56C, 0x1D585, 1},   {0x1D5A0, 0x1D5B9, 1},
            {0x1D5D4, 0x1D5ED, 1},    {0x1D608, 0x1D621, 1},   {0x1D63C, 0x1D655, 1},
            {0x1D670, 0x1D689, 1},    {0x1D6A8, 0x1D6C0, 1},   {0x1D6E2, 0x1D6FA, 1},
            {0x1D71C, 0x1D734, 1},    {0x1D756, 0x1D76E, 1},   {0x1D790, 0x1D7A8, 1},
            {0x1D7CA, 0x1E900, 4406}, {0x1E901, 0x1E921, 1}};
        for (const auto& range : uppercase) {
            if (point >= range[0] && point <= range[1] && (point - range[0]) % range[2] == 0) {
                return true;
            }
        }
        return false;
    };
    if (exported(t.name(row)) && !exported(destination)) {
        for (const auto& site : settled_sites(snap, snap.row_node(row), scan)) {
            const auto& rec = *snap.files()[site.file];
            if (rec.language() == "go" && !same_package(from, rec.extracted->facts(), rec.path)) {
                return MutationBlocker{"destination would hide a Go export", rec.path,
                                       site.line + 1};
            }
        }
    }
    return std::nullopt;
}

struct HeldDefinition {
    FileText text;
    std::optional<analysis::extract::FileFacts> updated;
};

std::optional<MutationBlocker> check_definition(const IndexSnapshot& snap, Row row,
                                                std::optional<std::string_view> destination,
                                                const NameScan& scan,
                                                std::deque<HeldDefinition>& held,
                                                std::vector<MutationDefinition>& definitions) {
    const auto& rec = *snap.files()[snap.row_file(row)];
    const auto def = snap.row_def(row);
    const auto& indexed = rec.extracted->facts();
    const auto* language = snap.languages().find(indexed.language);
    if (stopped(scan)) {
        return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
    }
    auto& storage = held.emplace_back(FileText(scan, rec.path), std::nullopt);
    const auto& text = storage.text;
    if (!text.present()) {
        return MutationBlocker{"mutation evidence could not be read", rec.path, 1};
    }
    if (!language) {
        return std::nullopt;
    }
    auto& updated = storage.updated;
    auto live_def = def;
    if (core::hash128(text.view()) != rec.content) {
        if (!scan.buffer) {
            return MutationBlocker{"definition changed since it was indexed", rec.path, 1};
        }
        auto fresh = analysis::extract::extract_file_facts(
            *language, text.view(), {.registry = &snap.languages(), .stop = scan.stop, .skip = {}});
        if (!fresh) {
            return MutationBlocker{"current definition could not be checked", rec.path, 1};
        }
        updated.emplace(std::move(fresh.value()));
        const auto& was = indexed.defs;
        const auto& now = updated->defs;
        const auto target = indexed.str(was.qualified_name[def]);
        for (live_def = 0; live_def < now.size(); ++live_def) {
            if (updated->str(now.qualified_name[live_def]) == target &&
                now.kind[live_def] == was.kind[def] && now.ordinal[live_def] == was.ordinal[def]) {
                break;
            }
        }
        if (live_def == now.size()) {
            return MutationBlocker{"current definition no longer matches the index", rec.path, 1};
        }
    }
    const MutationDefinition from{updated ? *updated : indexed, live_def, rec.path, text.view()};
    if (auto reason = mutation_hook(*language, from, destination, scan.stop)) {
        return reason;
    }
    if (destination && from.facts.language == "go") {
        if (auto reason = go_destination(snap, row, from, *destination, scan)) {
            return reason;
        }
    }
    definitions.push_back(from);
    if (stopped(scan)) {
        return MutationBlocker{"mutation evidence scan stopped", rec.path, 1};
    }
    return std::nullopt;
}

} // namespace

std::string MutationBlocker::message() const {
    return reason + " at " + path + ':' + std::to_string(line);
}

std::optional<MutationBlocker> mutation_blocker(const IndexSnapshot& snap, analysis::index::Row row,
                                                std::optional<std::string_view> destination,
                                                const NameScan& scan,
                                                std::span<const std::uint32_t> family) {
    std::deque<HeldDefinition> held;
    std::vector<MutationDefinition> definitions;
    if (auto reason = check_definition(snap, row, destination, scan, held, definitions)) {
        return reason;
    }
    std::unordered_set<Row> checked{row};
    for (const auto node : family) {
        for (const auto part : snap.graph().entity(node)) {
            const auto other = snap.graph().ref(part).row;
            if (other != analysis::index::SymbolTable::kNoRow && checked.insert(other).second) {
                if (auto reason =
                        check_definition(snap, other, destination, scan, held, definitions)) {
                    return reason;
                }
            }
        }
    }
    return mutation_uses(snap, definitions, scan, destination);
}

} // namespace ulsp::indexer
