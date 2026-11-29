#pragma once

#include "lucid/core/memory_bus.hpp"
#include "lucid/switch/executable.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace lucid::switchfmt {

struct NsoMappedRegion {
    std::uint64_t address{};
    std::size_t size{};
};

struct NsoLoadInfo {
    std::uint64_t image_base{};
    std::uint64_t entry_point{};
    std::uint64_t text_address{};
    std::uint64_t rodata_address{};
    std::uint64_t data_address{};
    std::uint64_t bss_address{};
    std::uint64_t stack_address{};
    std::uint64_t stack_pointer{};
    std::size_t stack_size{};
    std::uint64_t image_memory_bytes{};
    std::uint32_t loaded_segments{};
    bool execute_only{};
    std::array<NsoMappedRegion, 4U> mapped_regions{};
    std::size_t mapped_region_count{};
};

// Loads plaintext NSO0 modules into a checked guest address space. LZ4 block
// compression and flagged SHA-256 checks are supported. ZBIC/Zstandard,
// dynamic symbol resolution, imports, MOD0 relocation, and title launch
// metadata are deliberately outside this loader's current profile.
class NsoLoader final {
public:
    [[nodiscard]] bool load(
        std::span<const std::uint8_t> image,
        core::MemoryBus& memory,
        std::uint64_t image_base,
        std::uint64_t entry_offset,
        NsoLoadInfo& info,
        std::string* error = nullptr) const;

    [[nodiscard]] bool unload(
        core::MemoryBus& memory,
        NsoLoadInfo& info,
        std::string* error = nullptr) const;
};

} // namespace lucid::switchfmt
