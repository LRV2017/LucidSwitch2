#pragma once

#include "lucid/core/emulator.hpp"
#include "lucid/core/memory_bus.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>

namespace lucid::switchfmt {

inline constexpr std::uint64_t DefaultNroInstructionBudget = 100000U;
inline constexpr std::uint64_t MaximumNroInstructionBudget = 10000000U;
inline constexpr std::uint64_t NroHomebrewStackSize = 64ULL * 1024ULL;

struct NroMappedRegion {
    std::uint64_t address{};
    std::size_t size{};
};

struct NroLoadInfo {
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
    std::uint64_t relocations_applied{};
    std::array<NroMappedRegion, 4U> mapped_regions{};
    std::size_t mapped_region_count{};
};

// Loads the same bounded plaintext NRO0 profile as the standalone runner
// into an existing address space. Each segment is mapped with final W^X
// permissions after its relocated bytes have been copied.
[[nodiscard]] bool load_restricted_nro_memory_image(
    std::span<const std::uint8_t> image,
    core::MemoryBus& memory,
    std::uint64_t image_base,
    NroLoadInfo& info,
    std::string* error = nullptr);

[[nodiscard]] bool unload_restricted_nro_memory_image(
    core::MemoryBus& memory,
    NroLoadInfo& info,
    std::string* error = nullptr);

struct NroHomebrewRunReport {
    std::uint64_t image_base{};
    std::uint64_t entry_point{};
    std::uint64_t stack_pointer{};
    std::uint64_t instruction_budget{};
    std::uint64_t instructions_retired{};
    std::uint64_t register_x0{};
    std::uint64_t relocations_applied{};
    std::uint64_t program_counter{};
    core::RunResult run_result{core::RunResult::NotInitialized};
    cpu::StepResult last_step{cpu::StepResult::Executed};
};

// Runs only a bounded, plaintext, uncompressed NRO homebrew image whose entry
// stub branches directly into its text segment. Supports only relative MOD0
// relocations; no imports, symbol linking, Horizon services, protected content,
// or host-native code execution.
[[nodiscard]] bool run_restricted_nro_homebrew(
    const std::filesystem::path& path,
    std::uint64_t instruction_budget,
    NroHomebrewRunReport& report,
    std::string* error = nullptr);

} // namespace lucid::switchfmt
