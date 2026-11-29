#include "lucid/kernel/runtime.hpp"
#include "lucid/switch/nso_loader.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
int failures = 0;

void expect(const bool condition, const char* message) {
    if (condition) std::cout << "[PASS] " << message << "\n";
    else { ++failures; std::cerr << "[FAIL] " << message << "\n"; }
}

void put32(std::vector<std::uint8_t>& bytes, const std::size_t offset,
           const std::uint32_t value) {
    for (std::size_t index = 0U; index < 4U; ++index)
        bytes[offset + index] = static_cast<std::uint8_t>(
            (value >> (index * 8U)) & 0xFFU);
}

void put64(std::vector<std::uint8_t>& bytes, const std::size_t offset,
           const std::uint64_t value) {
    for (std::size_t index = 0U; index < 8U; ++index)
        bytes[offset + index] = static_cast<std::uint8_t>(
            (value >> (index * 8U)) & 0xFFU);
}

void put_magic(std::vector<std::uint8_t>& bytes, const std::size_t offset,
               const std::array<std::uint8_t, 4U> magic) {
    for (std::size_t index = 0U; index < magic.size(); ++index)
        bytes[offset + index] = magic[index];
}

std::vector<std::uint8_t> make_nso() {
    // Text is a literal-only LZ4 block containing:
    //   MOVZ X0,#42
    //   B .
    // The fixture includes one raw rodata word, one raw data word and BSS.
    std::vector<std::uint8_t> bytes(0x111U, 0U);
    put_magic(bytes, 0U, {'N','S','O','0'});
    put32(bytes, 0x04U, 0U);
    put32(bytes, 0x08U, 0U);
    put32(bytes, 0x0CU, (1U << 0U) | (1U << 3U));

    put32(bytes, 0x10U, 0x100U);
    put32(bytes, 0x14U, 0x1000U);
    put32(bytes, 0x18U, 8U);
    put32(bytes, 0x1CU, 0U); // No module name.
    put32(bytes, 0x20U, 0x109U);
    put32(bytes, 0x24U, 0x2000U);
    put32(bytes, 0x28U, 4U);
    put32(bytes, 0x2CU, 0U);
    put32(bytes, 0x30U, 0x10DU);
    put32(bytes, 0x34U, 0x3000U);
    put32(bytes, 0x38U, 4U);
    put32(bytes, 0x3CU, 16U);

    for (std::size_t index = 0U; index < 32U; ++index)
        bytes[0x40U + index] = static_cast<std::uint8_t>(0x20U + index);

    put32(bytes, 0x60U, 9U); // Text compressed size.
    put32(bytes, 0x64U, 4U);
    put32(bytes, 0x68U, 4U);

    // SHA-256 of 40 05 80 D2 00 00 00 14 (the decompressed text).
    constexpr std::array<std::uint8_t, 32U> text_hash{
        0xEB,0xDE,0x20,0x67,0x77,0x4B,0xBF,0x04,
        0x17,0xAE,0xEB,0xEC,0xDB,0x12,0xA0,0x78,
        0x3A,0xDC,0x87,0x34,0x0F,0x8E,0x59,0x14,
        0x31,0x52,0x9B,0xCF,0xBF,0x41,0xB2,0xD0
    };
    std::copy(text_hash.begin(), text_hash.end(), bytes.begin() + 0xA0U);

    bytes[0x100U] = 0x80U; // Eight literal bytes, terminal LZ4 sequence.
    const std::array<std::uint8_t, 8U> text{
        0x40U,0x05U,0x80U,0xD2U, // MOVZ X0,#42
        0x00U,0x00U,0x00U,0x14U  // B .
    };
    std::copy(text.begin(), text.end(), bytes.begin() + 0x101U);
    bytes[0x109U] = 0x11U;
    bytes[0x10AU] = 0x22U;
    bytes[0x10BU] = 0x33U;
    bytes[0x10CU] = 0x44U;
    bytes[0x10DU] = 0xAAU;
    bytes[0x10EU] = 0xBBU;
    bytes[0x10FU] = 0xCCU;
    bytes[0x110U] = 0xDDU;
    return bytes;
}

void test_nso_load_and_unload() {
    using namespace lucid;
    core::MemoryBus memory;
    switchfmt::NsoLoader loader;
    const auto image = make_nso();
    switchfmt::NsoLoadInfo info{};
    std::string error;
    expect(loader.load(image, memory, 0x100000U, 0x1000U, info, &error),
        "decode and load an NSO with a compressed text segment");
    expect(info.entry_point == 0x101000U &&
           info.text_address == 0x101000U &&
           info.rodata_address == 0x102000U &&
           info.data_address == 0x103000U &&
           info.bss_address == 0x103004U,
        "translate NSO segment offsets into the supplied guest image base");
    expect(info.loaded_segments == 3U &&
           info.image_memory_bytes == 32U &&
           info.mapped_region_count == 4U,
        "account text, rodata, data and BSS mappings");

    std::array<std::uint8_t, 8U> decoded_text{};
    std::array<std::uint8_t, 4U> decoded_rodata{};
    std::array<std::uint8_t, 4U> decoded_data{};
    std::array<std::uint8_t, 16U> zero_bss{};
    expect(memory.read(info.text_address, decoded_text, &error) &&
           decoded_text[0] == 0x40U && decoded_text[1] == 0x05U &&
           decoded_text[2] == 0x80U && decoded_text[3] == 0xD2U &&
           decoded_text[7] == 0x14U,
        "decompress the text segment into executable guest bytes");
    expect(memory.read(info.rodata_address, decoded_rodata, &error) &&
           decoded_rodata[0] == 0x11U && decoded_rodata[3] == 0x44U,
        "copy the uncompressed read-only data segment");
    expect(memory.read(info.data_address, decoded_data, &error) &&
           decoded_data[0] == 0xAAU && decoded_data[3] == 0xDDU,
        "copy the writable data segment");
    expect(memory.read(info.bss_address, zero_bss, &error) &&
           std::all_of(zero_bss.begin(), zero_bss.end(),
               [](const std::uint8_t value) { return value == 0U; }),
        "reserve zero-filled NSO BSS after the data segment");
    expect(!memory.write(info.text_address,
               std::span<const std::uint8_t>(decoded_text.data(), 1U), &error) &&
           !memory.write(info.rodata_address,
               std::span<const std::uint8_t>(decoded_rodata.data(), 1U), &error) &&
           memory.write(info.data_address,
               std::span<const std::uint8_t>(decoded_data.data(), 1U), &error),
        "enforce RX text, read-only rodata and RW data permissions");

    expect(loader.unload(memory, info, &error) &&
           memory.region_count() == 0U && info.mapped_region_count == 0U,
        "unmap every NSO segment and BSS region on cleanup");
}

void test_nso_integrity_and_compression_rejection() {
    using namespace lucid;
    switchfmt::NsoLoader loader;
    core::MemoryBus memory;
    switchfmt::NsoLoadInfo info{};
    std::string error;

    auto damaged = make_nso();
    damaged[0xA0U] ^= 0x01U;
    expect(!loader.load(damaged, memory, 0x100000U, 0x1000U, info, &error) &&
           memory.region_count() == 0U,
        "reject a compressed NSO segment with an invalid flagged SHA-256 hash");

    damaged = make_nso();
    damaged[0x100U] = 0x00U;
    damaged[0x101U] = 0x00U;
    damaged[0x102U] = 0x00U; // Zero LZ4 match offset.
    expect(!loader.load(damaged, memory, 0x100000U, 0x1000U, info, &error) &&
           memory.region_count() == 0U,
        "reject malformed LZ4 back-references before mapping guest memory");

    damaged = make_nso();
    put32(damaged, 0x0CU, (1U << 0U) | (1U << 7U));
    expect(!loader.load(damaged, memory, 0x100000U, 0x1000U, info, &error) &&
           memory.region_count() == 0U,
        "explicitly reject ZBIC/Zstandard-compressed sections");

    damaged = make_nso();
    expect(!loader.load(damaged, memory, 0x100000U, 0x3000U, info, &error),
        "reject an entry offset outside the NSO text section");
    expect(!loader.load(make_nso(), memory, 0x100001U, 0x1000U, info, &error),
        "reject an unaligned NSO image base");

    auto nro = damaged;
    put_magic(nro, 0U, {'N','R','O','0'});
    expect(!loader.load(nro, memory, 0x100000U, 0x1000U, info, &error),
        "reject non-NSO executable input");
}

void test_nso_loads_and_runs_in_process_runtime() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::uint32_t process = 0U;
    std::string error;
    expect(runtime.create_process("nso-homebrew-test", process, &error),
        "create a process for integrated NSO loading");

    constexpr std::uint64_t image_base = 0x100000U;
    constexpr std::uint64_t entry_offset = 0x1000U;
    constexpr std::uint64_t stack_base = 0x80000000U;
    constexpr std::size_t stack_size = 0x1000U;
    switchfmt::NsoLoadInfo info{};
    expect(runtime.load_process_nso(process, make_nso(), image_base,
               entry_offset, stack_base, stack_size, info, &error),
        "load NSO text, rodata, data, BSS and stack into the process address space");
    expect(info.entry_point == image_base + entry_offset &&
           info.stack_pointer == stack_base + stack_size &&
           runtime.process_memory_bytes(process) == stack_size + 32U,
        "account the process NSO image and aligned stack in its memory budget");

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    expect(runtime.create_thread(process, info.entry_point, info.stack_pointer,
               8U, 0U, thread, &error) &&
           runtime.schedule_next(scheduled, &error) && scheduled == thread,
        "create and schedule the NSO main thread at the provided entry offset");

    kernel::ThreadRunReport report{};
    kernel::ThreadInfo thread_info{};
    expect(runtime.run_current(2U, report, &error) &&
           runtime.get_thread(thread, thread_info) &&
           report.instructions_executed == 2U &&
           thread_info.context.x[0] == 42U &&
           thread_info.context.program_counter == info.entry_point + 4U &&
           thread_info.state == kernel::ThreadState::Running,
        "execute decompressed NSO A64 instructions in the real process runtime");

    expect(runtime.terminate_process(process, &error) &&
           runtime.process_memory_bytes(process) == 0U,
        "release the NSO image, BSS and stack with its process");
}
} // namespace

int main() {
    test_nso_load_and_unload();
    test_nso_integrity_and_compression_rejection();
    test_nso_loads_and_runs_in_process_runtime();
    if (failures != 0) {
        std::cerr << failures << " NSO loader test(s) failed.\n";
        return 1;
    }
    std::cout << "All NSO loader tests passed.\n";
    return 0;
}
