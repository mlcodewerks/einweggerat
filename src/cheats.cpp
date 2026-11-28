#include "cheats.h"
#include "common.h"
#include <charconv>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string_view>
#include <utility>

namespace {
constexpr size_t max_cheat_file_size = 8 * 1024 * 1024;
using Fields = std::map<std::string, std::string>;

std::string_view trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos)
        return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::string config_value(std::string_view text) {
    text = trim(text);
    if (text.empty() || text.front() != '"')
        return std::string(trim(text.substr(0, text.find('#'))));

    std::string value;
    for (size_t i = 1; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\' && i + 1 < text.size() && (text[i + 1] == '"' || text[i + 1] == '\\')) {
            value += text[++i];
        } else if (c == '"') {
            const auto tail = trim(text.substr(i + 1));
            if (tail.empty() || tail.front() == '#')
                return value;
            value += c;
        } else {
            value += c;
        }
    }
    throw std::runtime_error("Unterminated value in cheat file");
}

uint32_t number(std::string_view text, std::string_view key) {
    text = trim(text);
    int base = 10;
    if (text.substr(0, 2) == "0x" || text.substr(0, 2) == "0X") {
        text.remove_prefix(2);
        base = 16;
    }
    uint32_t value;
    if (!text.empty()) {
        const auto result = std::from_chars(text.data(), text.data() + text.size(), value, base);
        if (result.ec == std::errc{} && result.ptr == text.data() + text.size())
            return value;
    }
    throw std::runtime_error("Invalid number for " + std::string(key) + " in cheat file");
}

std::string take(Fields &fields, const char *key, const char *fallback = "") {
    auto field = fields.extract(key);
    return field.empty() ? std::string(fallback) : std::move(field.mapped());
}

uint32_t take_number(Fields &fields, const char *key, const char *fallback = "0") {
    return number(take(fields, key, fallback), key);
}

bool take_bool(Fields &fields, const char *key) {
    const auto value = take(fields, key, "false");
    if (value == "true" || value == "1")
        return true;
    if (value == "false" || value == "0")
        return false;
    throw std::runtime_error(std::string("Invalid boolean for ") + key + " in cheat file");
}

Cheat make_cheat(Fields fields) {
    Cheat cheat;
    cheat.description = take(fields, "desc");
    cheat.code = take(fields, "code");
    cheat.enabled = take_bool(fields, "enable");
    const auto handler = take_number(fields, "handler");
    if (handler > 1)
        throw std::runtime_error("Unknown cheat handler");
    if (handler == 1) {
        auto &memory = cheat.memory.emplace();
        const auto operation = take_number(fields, "cheat_type", "1");
        memory.size_index = take_number(fields, "memory_search_size", "3");
        if (operation > uint32_t(CheatOperation::IfGreater) || memory.size_index > 5)
            throw std::runtime_error("Invalid memory cheat operation or size");
        memory.operation = static_cast<CheatOperation>(operation);
        memory.address = take_number(fields, "address");
        memory.mask = take_number(fields, "address_bit_position");
        memory.value = take_number(fields, "value");
        memory.repeat = take_number(fields, "repeat_count", "1");
        memory.address_step = take_number(fields, "repeat_add_to_address", "1");
        memory.value_step = take_number(fields, "repeat_add_to_value");
        memory.big_endian = take_bool(fields, "big_endian");
    }
    cheat.extra_fields = std::move(fields);
    return cheat;
}

uint8_t *find_memory(const CheatMemoryRegion *regions, size_t count, uint64_t offset, unsigned width,
                     bool write = false) {
    for (size_t i = 0; i < count; ++i) {
        const auto &region = regions[i];
        if (offset < region.size) {
            if (!region.data || width > region.size - offset || (write && !region.writable))
                return nullptr;
            return region.data + offset;
        }
        offset -= region.size;
    }
    return nullptr;
}

uint32_t read_value(const uint8_t *data, unsigned width, bool big_endian) {
    uint32_t value = 0;
    for (unsigned byte = 0; byte < width; ++byte)
        value |= uint32_t(data[big_endian ? width - 1 - byte : byte]) << (8 * byte);
    return value;
}

bool write_values(const MemoryCheat &cheat, uint32_t value, unsigned bits, unsigned width,
                  const CheatMemoryRegion *regions, size_t count) {
    uint64_t bit_address = uint64_t(cheat.address) * 8;
    const uint64_t step = uint64_t(cheat.address_step) * bits;
    uint32_t mask = cheat.mask & 0xff;
    // A sub-byte code stores its value in the bit positions selected by the mask.
    if (bits < 8) {
        if (mask == 0)
            return false;
        while ((mask & 1) == 0) {
            mask >>= 1;
            value >>= 1;
            ++bit_address;
        }
    }
    for (uint32_t i = 0; i < cheat.repeat; ++i) {
        auto *data = find_memory(regions, count, bit_address / 8, width, true);
        if (!data)
            return false;
        if (bits < 8) {
            const unsigned shift = unsigned(bit_address % 8);
            const uint32_t byte_mask = mask << shift;
            *data = uint8_t((*data & ~byte_mask) | ((value << shift) & byte_mask));
        } else {
            for (unsigned byte = 0; byte < width; ++byte)
                data[cheat.big_endian ? width - 1 - byte : byte] = uint8_t(value >> (8 * byte));
        }
        bit_address += step;
        value += cheat.value_step;
    }
    return true;
}
} // namespace

std::vector<Cheat> load_cheat_file(const fs::path &path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file)
        throw std::runtime_error("Cannot open " + path.u8string());
    const auto size = file.tellg();
    if (size < 0 || uint64_t(size) > max_cheat_file_size)
        throw std::runtime_error("Cheat file exceeds the 8 MiB limit");
    std::string contents(static_cast<size_t>(size), '\0');
    file.seekg(0);
    if (!file.read(contents.data(), size) || contents.find('\0') != contents.npos)
        throw std::runtime_error("Cannot read cheat file as text");

    std::map<uint32_t, Fields> entries;
    std::optional<uint32_t> declared_count;
    std::string_view lines = contents;
    if (lines.substr(0, 3) == "\xef\xbb\xbf")
        lines.remove_prefix(3);
    while (!lines.empty()) {
        const auto newline = lines.find('\n');
        const auto line = trim(lines.substr(0, newline));
        lines.remove_prefix(newline == lines.npos ? lines.size() : newline + 1);
        if (line.empty() || line.front() == '#' || line.front() == ';')
            continue;
        const auto equals = line.find('=');
        if (equals == line.npos)
            continue;
        const auto key = trim(line.substr(0, equals));
        if (key == "cheats") {
            declared_count = number(config_value(line.substr(equals + 1)), key);
            continue;
        }
        if (key.substr(0, 5) != "cheat")
            continue;
        const auto separator = key.find('_', 5);
        if (separator == key.npos || separator == 5 || separator + 1 == key.size())
            continue;
        const auto index = number(key.substr(5, separator - 5), key);
        if (index < max_cheats)
            entries[index][std::string(key.substr(separator + 1))] = config_value(line.substr(equals + 1));
    }
    if (!declared_count || *declared_count > max_cheats)
        throw std::runtime_error("Missing or invalid cheat count");
    std::vector<Cheat> cheats;
    for (auto &[index, fields] : entries) {
        if (index >= *declared_count)
            break;
        cheats.push_back(make_cheat(std::move(fields)));
    }
    if (cheats.empty() && *declared_count != 0)
        throw std::runtime_error("No cheat entries found");
    return cheats;
}

void save_cheat_file(const fs::path &path, const std::vector<Cheat> &cheats) {
    std::ostringstream output;
    output << "cheats = " << cheats.size() << '\n';
    for (size_t i = 0; i < cheats.size(); ++i) {
        const auto &cheat = cheats[i];
        const std::string prefix = "cheat" + std::to_string(i) + '_';
        auto field = [&](const std::string &key, const std::string &value) {
            if (value.find_first_of("\r\n") != value.npos || value.find('\0') != value.npos)
                throw std::runtime_error("Cheat fields must fit on one line");
            output << prefix << key << " = " << std::quoted(value) << '\n';
        };
        auto numeric_field = [&](const char *key, uint32_t value) { field(key, std::to_string(value)); };
        output << '\n';
        field("desc", cheat.description);
        field("code", cheat.code);
        field("enable", cheat.enabled ? "true" : "false");
        numeric_field("handler", cheat.memory.has_value());
        if (cheat.memory) {
            const auto &m = *cheat.memory;
            numeric_field("cheat_type", uint32_t(m.operation));
            numeric_field("address", m.address);
            numeric_field("address_bit_position", m.mask);
            numeric_field("value", m.value);
            numeric_field("memory_search_size", m.size_index);
            numeric_field("repeat_count", m.repeat);
            numeric_field("repeat_add_to_address", m.address_step);
            numeric_field("repeat_add_to_value", m.value_step);
            field("big_endian", m.big_endian ? "true" : "false");
        }
        for (const auto &[key, value] : cheat.extra_fields)
            field(key, value);
    }
    const auto text = output.str();
    if (text.size() > max_cheat_file_size || cheats.size() > max_cheats)
        throw std::runtime_error("Cheat list exceeds the file limits");
    write_file(path, text.data(), text.size());
}

bool apply_memory_cheats(const std::vector<MemoryCheat> &cheats, const CheatMemoryRegion *regions,
                         size_t region_count) {
    bool skip_next = false;
    bool success = true;
    for (const auto &cheat : cheats) {
        if (std::exchange(skip_next, false) || cheat.operation == CheatOperation::Disabled)
            continue;
        const unsigned bits = 1u << cheat.size_index;
        const unsigned width = std::max(1u, bits / 8);
        const auto *data = find_memory(regions, region_count, cheat.address, width);
        if (!data) {
            success = false;
            skip_next = cheat.operation >= CheatOperation::IfEqual;
            continue;
        }
        const auto current = read_value(data, width, cheat.big_endian);
        auto value = cheat.value;
        switch (cheat.operation) {
        case CheatOperation::Set: break;
        case CheatOperation::Increase: value = current + value; break;
        case CheatOperation::Decrease: value = current - value; break;
        case CheatOperation::IfEqual: skip_next = value != current; continue;
        case CheatOperation::IfNotEqual: skip_next = value == current; continue;
        case CheatOperation::IfLess: skip_next = value >= current; continue;
        case CheatOperation::IfGreater: skip_next = value <= current; continue;
        case CheatOperation::Disabled: continue;
        }
        if (!write_values(cheat, value, bits, width, regions, region_count))
            success = false;
    }
    return success;
}
