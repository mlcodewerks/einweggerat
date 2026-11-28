#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

enum class CheatOperation : uint32_t {
    Disabled, Set, Increase, Decrease, IfEqual, IfNotEqual, IfLess, IfGreater
};

struct MemoryCheat {
    CheatOperation operation = CheatOperation::Set;
    uint32_t address = 0, value = 0, mask = 0;
    uint32_t size_index = 3; // 1, 2, 4, 8, 16 or 32 bits, encoded as log2.
    uint32_t repeat = 1, address_step = 1, value_step = 0;
    bool big_endian = false;
};

struct Cheat {
    std::string description, code;
    bool enabled = false;
    std::optional<MemoryCheat> memory;
    std::map<std::string, std::string> extra_fields;
};

struct CheatMemoryRegion {
    uint8_t *data;
    size_t size;
    bool writable = true;
};

inline constexpr size_t max_cheats = 16384;
inline constexpr uint32_t max_cheat_writes_per_frame = 65536;

std::vector<Cheat> load_cheat_file(const std::filesystem::path &path);
void save_cheat_file(const std::filesystem::path &path, const std::vector<Cheat> &cheats);
bool apply_memory_cheats(const std::vector<MemoryCheat> &cheats, const CheatMemoryRegion *regions,
                         size_t region_count);
