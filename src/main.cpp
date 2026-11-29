#include "lucid/core/emulator.hpp"
#include "lucid/kernel/runtime.hpp"
#include "lucid/ipc/cmif.hpp"
#include "lucid/ipc/kernel_bridge.hpp"
#include "lucid/cpu/block_cache.hpp"
#include "lucid/core/memory_bus.hpp"
#include "lucid/gpu/vulkan_backend.hpp"
#include "lucid/gpu/software_backend.hpp"
#include "lucid/gpu/window_presenter.hpp"
#include "lucid/homebrew/package.hpp"
#include "lucid/switch/executable.hpp"
#include "lucid/switch/compatibility.hpp"
#include "lucid/switch/homebrew_loader.hpp"
#include "lucid/switch/nsp_package.hpp"
#include "lucid/switch2/cpu_cluster.hpp"
#include "lucid/switch2/homebrew_elf_loader.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr const char* kVersion = "0.42.0";
constexpr std::uint64_t kDemoBase = 0x1000U;
constexpr std::uint64_t kDemoInstructionBudget = 16U;
constexpr std::uint64_t kDefaultHomebrewBudget = 100000U;
constexpr std::uint64_t kMaximumHomebrewBudget = 10000000U;
constexpr std::uint64_t kLoaderReserve = 64U * 1024U;
constexpr std::uint64_t kPageSize = 4096U;
constexpr std::uint64_t kLowerAddressLimit = 1ULL << 48U;

void print_help() {
    std::cout
        << "LucidSwitch2 " << kVersion << "\n"
        << "Clean-room console emulation research scaffold\n\n"
        << "Usage:\n"
        << "  lucidswitch2              Open the interactive launcher menu\n"
        << "  lucidswitch2 --menu       Open the interactive launcher menu\n"
        << "  lucidswitch2 --help       Show this help\n"
        << "  lucidswitch2 --version    Show version\n"
        << "  lucidswitch2 --self-test  Run memory and CPU smoke checks\n"
        << "  lucidswitch2 --run        Execute a bounded synthetic A64 demo\n"
        << "  lucidswitch2 --gpu-info   Check optional Vulkan device support\n"
        << "  lucidswitch2 --switch2-cpu-demo  Run the Switch 2 eight-core CPU-context demo\n"
        << "  lucidswitch2 --kernel-svc-demo  Run guest process/thread SVC integration demo\n"
        << "  lucidswitch2 --guest-ipc-demo  Run a guest HIPC/CMIF round-trip demo\n"
        << "  lucidswitch2 --nso-loader-demo  Load and execute a synthetic NSO module\n"
        << "  lucidswitch2 --nro-process-demo  Load and execute a synthetic NRO in the process runtime\n"
        << "  lucidswitch2 --guest-thread-demo  Run guest CreateThread and scheduler handoff\n"
        << "  lucidswitch2 --guest-process-demo  Run guest CreateProcess and isolated ELF execution\n"
        << "  lucidswitch2 --graphics-demo [--window] [--vulkan]  Render an original test scene\n"
        << "  lucidswitch2 --create-homebrew-sample <output.lxp>\n"
        << "  lucidswitch2 --inspect-homebrew <program.lxp>\n"
        << "  lucidswitch2 --inspect-switch-executable <program.nro|program.nso>\n"
        << "  lucidswitch2 --compat-report <switch|switch2|all>\n"
        << "  lucidswitch2 --inspect-nsp <game.nsp>\n"
        << "  lucidswitch2 --run-nro <homebrew.nro> [instruction-budget]\n"
        << "  lucidswitch2 --run-homebrew <program.lxp> [instruction-budget]\n\n"
        << "NRO execution is restricted to plaintext NRO0 and relative relocations only; no Horizon OS, imported-module linking, or commercial games.\n"
        << "Protected NSP/XCI/NCA content and production/title-key decryption are not supported.\n";
}

bool parse_instruction_budget(const char* text, std::uint64_t& budget) {
    if (text == nullptr || *text == '\0') return false;
    const char* end = text;
    while (*end != '\0') ++end;
    const auto result = std::from_chars(text, end, budget);
    return result.ec == std::errc{} && result.ptr == end &&
           budget > 0U && budget <= kMaximumHomebrewBudget;
}

int run_gpu_info() {
    using lucid::gpu::VulkanBackend;
    if (!VulkanBackend::compiled_with_native_pipeline()) {
        const auto capabilities = VulkanBackend{}.capabilities();
        std::cout << "Vulkan SDK: "
                  << (VulkanBackend::compiled_with_vulkan() ? "available" : "not detected")
                  << "\n"
                  << "Native shader pipeline: not compiled\n"
                  << "Software reference renderer: available\n"
                  << capabilities.description << "\n";
        return 0;
    }

    VulkanBackend backend;
    std::string error;
    if (!backend.initialize(&error)) {
        std::cerr << "Native Vulkan initialization failed: " << error << "\n";
        return 1;
    }
    const auto capabilities = backend.capabilities();
    std::cout << "Vulkan SDK: available\n"
              << "Selected Vulkan device: " << backend.name() << "\n"
              << "Native shader pipeline: available\n"
              << "GPU indexed geometry and textures: "
              << (capabilities.indexed_geometry && capabilities.textures_and_samplers
                    ? "available" : "unavailable") << "\n"
              << "Hardware-class device: "
              << (capabilities.hardware_rasterization
                    ? "discrete/integrated GPU" : "software or other Vulkan device") << "\n"
              << "Vulkan swapchain presentation: "
              << (VulkanBackend::compiled_with_vulkan_window()
                    ? "compiled (requires a compatible desktop surface)" : "not compiled")
              << "\n"
              << capabilities.description << "\n";
    return 0;
}

int render_scene(lucid::gpu::GraphicsBackend& renderer,
                 std::vector<std::uint32_t>& pixels,
                 std::string& error) {
    using namespace lucid::gpu;
    if (!renderer.begin_frame(320U, 180U, &error) ||
        !renderer.clear(0x0B1020FFU, &error) ||
        !renderer.clear_depth(1.0F, &error)) {
        return 1;
    }

    const std::array<GraphicsVertex, 4U> vertices{{
        {48.0F, 28.0F, 0.35F, 0xFFFFFFFFU, 0.0F, 0.0F},
        {272.0F, 28.0F, 0.35F, 0xFFFFFFFFU, 4.0F, 0.0F},
        {272.0F, 152.0F, 0.35F, 0xFFFFFFFFU, 4.0F, 3.0F},
        {48.0F, 152.0F, 0.35F, 0xFFFFFFFFU, 0.0F, 3.0F}
    }};
    constexpr std::array<std::uint32_t, 6U> indices{
        0U, 1U, 2U, 0U, 2U, 3U
    };
    if (!renderer.draw_indexed(vertices, indices, 1U, &error) ||
        !renderer.present_frame(&error)) return 1;

    if (!pixels.empty() && !renderer.readback(pixels, &error)) return 1;
    return 0;
}

int run_native_graphics_demo(const bool use_window) {
    using namespace lucid::gpu;
    VulkanBackend renderer;
    std::string error;
    const bool use_vulkan_window =
        use_window && VulkanBackend::compiled_with_vulkan_window();
    const bool initialized = use_vulkan_window
        ? renderer.initialize_window("LucidSwitch2 Native Vulkan Demo",
                                     960U, 540U, &error)
        : renderer.initialize(&error);
    if (!initialized) {
        std::cerr << "Native Vulkan setup failed: " << error << "\n";
        return 1;
    }

    constexpr std::array<std::uint32_t, 4U> texels{
        0x26D7FFFFU, 0xFF4FA3FFU, 0x7A5CFFFFU, 0x42E6B9FFU
    };
    const SamplerDesc sampler{
        TextureFilter::Nearest, TextureFilter::Nearest,
        TextureAddress::Repeat, TextureAddress::Repeat
    };
    if (!renderer.create_texture(1U, 2U, 2U, texels, sampler, &error)) {
        std::cerr << "Native Vulkan texture setup failed: " << error << "\n";
        return 1;
    }

    std::vector<std::uint32_t> pixels(use_vulkan_window ? 0U : 320U * 180U);
    if (use_vulkan_window) {
        while (renderer.window_open()) {
            renderer.poll_window_events();
            if (!renderer.window_open()) break;
            if (render_scene(renderer, pixels, error) != 0) {
                std::cerr << "Native Vulkan frame failed: " << error << "\n";
                return 1;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    } else {
        if (render_scene(renderer, pixels, error) != 0) {
            std::cerr << "Native Vulkan rendering failed: " << error << "\n";
            return 1;
        }
        std::cout << "[PASS] native Vulkan vertex shader and triangle-list input\n"
                  << "[PASS] GPU vertex and index buffers\n"
                  << "[PASS] GPU texture image, sampler, and fragment shader\n"
                  << "[PASS] depth-tested Vulkan render pass\n"
                  << "[PASS] GPU framebuffer readback\n"
                  << "Vulkan device: " << renderer.name() << "\n";
    }
    (void)renderer.destroy_texture(1U, &error);
    return 0;
}

int run_software_graphics_demo(const bool use_window) {
    using namespace lucid::gpu;
    SoftwareBackend renderer;
    std::string error;
    if (!renderer.initialize(&error)) {
        std::cerr << "Software graphics setup failed: " << error << "\n";
        return 1;
    }
    constexpr std::array<std::uint32_t, 4U> texels{
        0x26D7FFFFU, 0xFF4FA3FFU, 0x7A5CFFFFU, 0x42E6B9FFU
    };
    const SamplerDesc sampler{
        TextureFilter::Nearest, TextureFilter::Nearest,
        TextureAddress::Repeat, TextureAddress::Repeat
    };
    if (!renderer.create_texture(1U, 2U, 2U, texels, sampler, &error)) {
        std::cerr << "Software texture setup failed: " << error << "\n";
        return 1;
    }
    std::vector<std::uint32_t> pixels(320U * 180U);
    if (render_scene(renderer, pixels, error) != 0) {
        std::cerr << "Software graphics rendering failed: " << error << "\n";
        return 1;
    }
    std::cout << "[PASS] CPU reference triangle rasterization\n"
              << "[PASS] textured framebuffer readback\n";
    if (!use_window) return 0;

    WindowPresenter window;
    if (!window.initialize("LucidSwitch2 Software Graphics Preview",
                           960U, 540U, &error)) {
        std::cerr << "Software window preview unavailable: " << error << "\n";
        return 1;
    }
    while (!window.should_close()) {
        if (!window.present(pixels, 320U, 180U, &error)) {
            std::cerr << "Software window presentation failed: " << error << "\n";
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(16));
    }
    return 0;
}

int run_graphics_demo(const bool use_window, const bool force_vulkan) {
    using lucid::gpu::VulkanBackend;
    if (VulkanBackend::compiled_with_native_pipeline()) {
        if (use_window && !VulkanBackend::compiled_with_vulkan_window()) {
            if (force_vulkan) {
                std::cerr << "Vulkan swapchain support was not compiled; install SDL2 and rebuild.\n";
                return 1;
            }
            return run_software_graphics_demo(true);
        }
        return run_native_graphics_demo(use_window);
    }
    if (force_vulkan) {
        std::cerr << "Native Vulkan rendering is unavailable. Install the Vulkan SDK and glslc, then reconfigure.\n";
        return 1;
    }
    return run_software_graphics_demo(use_window);
}


int run_switch2_cpu_demo() {
    using lucid::core::MemoryBus;
    using lucid::switch2::CpuCluster;
    constexpr std::uint64_t base = 0x1000U;
    constexpr std::size_t region_size = 0x1000U;
    constexpr std::uint64_t instruction_budget = CpuCluster::CoreCount * 2U;
    MemoryBus memory;
    std::string error;
    if (!memory.map_region(base, region_size, &error)) {
        std::cerr << "Switch 2 CPU demo memory setup failed: " << error << "\n";
        return 1;
    }

    CpuCluster cluster;
    for (std::size_t core = 0; core < CpuCluster::CoreCount; ++core) {
        const std::uint32_t immediate = 42U + static_cast<std::uint32_t>(core);
        const std::uint32_t movz_x0 = 0xD2800000U | (immediate << 5U);
        constexpr std::uint32_t branch_to_self = 0x14000000U;
        const std::uint64_t entry = base + static_cast<std::uint64_t>(core) * 8U;
        std::array<std::uint8_t, 8U> program{};
        const std::array<std::uint32_t, 2U> words{movz_x0, branch_to_self};
        for (std::size_t word = 0; word < words.size(); ++word) {
            for (std::size_t byte = 0; byte < 4U; ++byte) {
                program[word * 4U + byte] = static_cast<std::uint8_t>(
                    (words[word] >> (byte * 8U)) & 0xFFU);
            }
        }
        if (!memory.write(entry, program, &error) ||
            !cluster.start_core(core, entry)) {
            std::cerr << "Switch 2 CPU core startup failed at core "
                      << core << ": " << error << "\n";
            return 1;
        }
    }

    const auto report = cluster.run_round_robin(memory, instruction_budget);
    if (report.instructions_executed != instruction_budget ||
        report.runnable_cores != CpuCluster::CoreCount ||
        report.faulted_cores != 0U) {
        std::cerr << "Switch 2 CPU cluster did not complete its bounded smoke test.\n";
        return 1;
    }

    std::cout << "Switch 2 eight-core CPU-context smoke test\n";
    for (std::size_t core = 0; core < CpuCluster::CoreCount; ++core) {
        const auto* context = cluster.context(core);
        if (context == nullptr || context->instructions_retired != 2U ||
            context->x[0] != 42ULL + static_cast<std::uint64_t>(core)) {
            std::cerr << "Unexpected architectural state on core " << core << ".\n";
            return 1;
        }
        std::cout << "  Core " << core << ": X0=" << context->x[0]
                  << ", retired=" << context->instructions_retired
                  << ", state=" << lucid::switch2::to_string(cluster.state(core))
                  << "\n";
    }
    std::cout << "[PASS] eight independent A64 contexts share one guest memory bus\n"
              << "[PASS] deterministic one-instruction round-robin execution\n"
              << "This is a CPU-cluster foundation only; no Horizon OS, Switch 2 GPU, "
                 "game loader, or commercial-game compatibility is implied.\n";
    return 0;
}

int run_synthetic_demo(const bool self_test) {
    lucid::core::Emulator emulator;
    std::string error;
    const lucid::core::EmulatorConfig config{kDemoBase, 0x1000U, kDemoBase};
    if (!emulator.initialize(config, &error)) {
        std::cerr << "Initialization failed: " << error << "\n";
        return 1;
    }
    // B +0: a deterministic loop to exercise bounded execution and branching.
    constexpr std::array<std::uint8_t, 4U> branch_to_self{0x00U, 0x00U, 0x00U, 0x14U};
    if (!emulator.load_program(kDemoBase, branch_to_self, &error)) {
        std::cerr << "Program loading failed: " << error << "\n";
        return 1;
    }
    const auto result = emulator.run(kDemoInstructionBudget);
    const bool passed =
        result == lucid::core::RunResult::InstructionLimitReached &&
        emulator.cpu_context().instructions_retired == kDemoInstructionBudget &&
        emulator.cpu_context().program_counter == kDemoBase &&
        emulator.state() == lucid::core::SessionState::Paused;
    if (!passed) {
        std::cerr << "Synthetic CPU demo failed: "
                  << lucid::core::to_string(result) << ", CPU step: "
                  << lucid::core::to_string(emulator.last_step_result()) << "\n";
        return 1;
    }
    std::cout << "[PASS] memory mapping and executable instruction fetch\n"
              << "[PASS] A64 branch execution\n"
              << "[PASS] bounded CPU execution and pause state\n"
              << "Retired instructions: "
              << emulator.cpu_context().instructions_retired << "\n"
              << (self_test
                    ? "Foundation self-test passed. No console compatibility is implied.\n"
                    : "Synthetic CPU demo completed. No game was loaded.\n");
    return 0;
}

int create_homebrew_sample(const std::filesystem::path& path) {
    lucid::homebrew::ProgramPackage program;
    // MOVZ X0, #42; MOVZ X1, #0xC0DE; B . in little-endian A64 form.
    program.code = {
        0x40U, 0x05U, 0x80U, 0xD2U,
        0xC1U, 0x1BU, 0x98U, 0xD2U,
        0x00U, 0x00U, 0x00U, 0x14U
    };
    program.bss_size = 256U;
    program.stack_size = 64U * 1024U;

    std::string error;
    if (!lucid::homebrew::write_program_file(path, program, &error)) {
        std::cerr << "Could not create homebrew sample: " << error << "\n";
        return 1;
    }
    std::cout << "Created original LXP sample: " << path.string() << "\n"
              << "Code bytes: " << program.code.size() << "\n"
              << "Entry offset: 0x" << std::hex << program.entry_offset << std::dec << "\n"
              << "Run with: lucidswitch2 --run-homebrew <file> 3\n";
    return 0;
}

int inspect_homebrew(const std::filesystem::path& path) {
    lucid::homebrew::ProgramPackage program;
    std::string error;
    if (!lucid::homebrew::read_program_file(path, program, &error)) {
        std::cerr << "LXP inspection failed: " << error << "\n";
        return 1;
    }
    std::cout << "LXP package version: " << lucid::homebrew::PackageVersion << "\n"
              << "Load address: 0x" << std::hex << program.load_address << std::dec << "\n"
              << "Entry offset: " << program.entry_offset << "\n"
              << "Code bytes: " << program.code.size() << "\n"
              << "Data bytes: " << program.data.size() << "\n"
              << "BSS bytes: " << program.bss_size << "\n"
              << "Stack bytes: " << program.stack_size << "\n"
              << "Payload checksum: valid (CRC-32)\n";
    return 0;
}

int inspect_switch_executable(const std::filesystem::path& path) {
    lucid::switchfmt::ExecutableInfo info{};
    std::string error;
    if (!lucid::switchfmt::inspect_executable_file(path, info, &error)) {
        std::cerr << "Switch executable inspection failed: " << error << "\n";
        return 1;
    }

    std::cout << "Executable format: " << lucid::switchfmt::to_string(info.format) << "\n"
              << "Version: " << info.version << "\n"
              << "Flags: 0x" << std::hex << info.flags << std::dec << "\n"
              << "Input bytes: " << info.input_size << "\n"
              << "BSS bytes: " << info.bss_size << "\n";
    if (info.format == lucid::switchfmt::ExecutableFormat::Nro0) {
        std::cout << "Declared image bytes: " << info.declared_image_size << "\n";
        std::cout << "Entry stub instruction: 0x" << std::hex
                  << info.entry_stub_instruction << std::dec << "\n"
                  << "MOD0 header offset: 0x" << std::hex
                  << info.module_header_location << std::dec << "\n"
                  << "Additional header offset: 0x" << std::hex
                  << info.additional_header_offset << std::dec << "\n"
                  << "ASET assets: " << (info.has_asset_section ? "present" : "not detected") << "\n";
    }
    if (info.uses_zstd_compression)
        std::cout << "Compression: Zstd-based NSO segments are declared\n";

    std::cout << "Build ID: ";
    for (const std::uint8_t byte : info.build_id) {
        std::cout << std::hex << std::setw(2) << std::setfill('0')
                  << static_cast<unsigned>(byte);
    }
    std::cout << std::dec << std::setfill(' ') << "\n";

    for (const auto& segment : info.segments) {
        std::cout << lucid::switchfmt::to_string(segment.kind)
                  << ": file=0x" << std::hex << segment.file_offset
                  << " stored=0x" << segment.stored_size
                  << " memory=0x" << segment.memory_offset
                  << " size=0x" << segment.memory_size << std::dec
                  << " compressed=" << (segment.compressed ? "yes" : "no")
                  << " hash-check=" << (segment.hash_required ? "yes" : "no")
                  << " execute-only=" << (segment.execute_only ? "yes" : "no")
                  << "\n";
    }
    std::cout << "Trailing bytes: " << info.trailing_bytes << "\n"
              << "Inspection only: no decryption, decompression, relocation, loading, or execution was performed.\n"
              << "NRO0/NSO0 metadata describes original Switch executable containers; it does not establish Switch 2 retail compatibility.\n";
    return 0;
}

int inspect_nsp_package(const std::filesystem::path& path) {
    lucid::switchfmt::NspPackageInfo info{};
    std::string error;
    if (!lucid::switchfmt::inspect_nsp_file(path, info, &error)) {
        std::cerr << "NSP import failed: " << error << "\n";
        return 1;
    }

    std::cout << "NSP package recognized (PFS0 directory valid)\n"
              << "Package bytes: " << info.package_size << "\n"
              << "Directory entries: " << info.file_count << "\n"
              << "NCA files: " << info.nca_count << "\n"
              << "CNMT-named NCA files: " << info.metadata_nca_count << "\n"
              << "Ticket files: " << info.ticket_count << "\n"
              << "Certificate files: " << info.certificate_count << "\n"
              << "Other files: " << info.other_file_count << "\n"
              << "PFS0 file-data offset: 0x" << std::hex
              << info.pfs0_data_offset << std::dec << "\n";

    std::cout << "Package contents:\n";
    for (const auto& file : info.files) {
        std::cout << "  " << file.name << " (" << file.size << " bytes)\n";
    }

    std::cout << "\nRecognized container only. NCA contents were not read or decrypted.\n"
              << "Not launchable: protected content handling, application loading, Horizon services, and guest GPU emulation are not implemented.\n"
              << "No ticket/title-key material was extracted or processed.\n";
    return 0;
}

int run_nro_homebrew(const std::filesystem::path& path,
                     const std::uint64_t instruction_budget) {
    lucid::switchfmt::NroHomebrewRunReport report{};
    std::string error;
    if (!lucid::switchfmt::run_restricted_nro_homebrew(
            path, instruction_budget, report, &error)) {
        std::cerr << "Restricted NRO loader rejected the file: " << error << "\n";
        return 1;
    }

    std::cout << "Restricted original-Switch NRO homebrew execution\n"
              << "Image base: 0x" << std::hex << report.image_base << "\n"
              << "Entry point: 0x" << report.entry_point << "\n"
              << "Final PC: 0x" << report.program_counter << "\n"
              << "Stack pointer: 0x" << report.stack_pointer << std::dec << "\n"
              << "Instruction budget: " << report.instruction_budget << "\n"
              << "Instructions retired: " << report.instructions_retired << "\n"
              << "X0: 0x" << std::hex << report.register_x0 << std::dec << "\n"
              << "Run result: " << lucid::core::to_string(report.run_result) << "\n"
              << "Last CPU step: " << lucid::core::to_string(report.last_step) << "\n"
              << "Runtime: bounded A64 interpreter; no Horizon OS or Switch GPU.\n"
              << "MOD0 relative relocations applied: " << report.relocations_applied << "\n"
              << "Unsupported: symbol-based relocations, dynamic imports, Horizon services, thread execution, audio, input, and display.\n";

    if (report.run_result != lucid::core::RunResult::InstructionLimitReached) {
        std::cerr << "The program reached an unsupported instruction or memory path; it did not complete a game session.\n";
        return 1;
    }
    std::cout << "[PASS] restricted NRO image loaded and ran to its instruction budget.\n";
    return 0;
}

int run_switch2_elf_homebrew(const std::filesystem::path& path,
                               const std::uint64_t instruction_budget) {
    constexpr std::uint64_t kMaximumElfFileBytes =
        lucid::switch2::HomebrewElfLoader::MaxImageMemoryBytes;
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        std::cerr << "Could not open the standalone AArch64 ELF image.\n";
        return 1;
    }
    const auto end = input.tellg();
    if (end <= std::streampos(0)) {
        std::cerr << "The ELF image is empty or its size could not be read.\n";
        return 1;
    }
    const auto length = static_cast<std::uint64_t>(
        static_cast<std::streamoff>(end));
    if (length > kMaximumElfFileBytes ||
        length > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        std::cerr << "The ELF image exceeds the configured file-size limit.\n";
        return 1;
    }
    std::vector<std::uint8_t> image(static_cast<std::size_t>(length));
    input.seekg(0, std::ios::beg);
    input.read(reinterpret_cast<char*>(image.data()),
               static_cast<std::streamsize>(image.size()));
    if (!input || input.gcount() != static_cast<std::streamsize>(image.size())) {
        std::cerr << "Could not read the complete ELF image.\n";
        return 1;
    }

    constexpr std::uint64_t stack_base = 0x0000F00000000000ULL;
    constexpr std::size_t stack_size = 1024U * 1024U;
    lucid::kernel::Runtime runtime;
    lucid::switch2::HomebrewElfLoadInfo load_info{};
    std::string error;
    std::uint32_t process_id = 0U;
    if (!runtime.create_process("switch2-homebrew-test", process_id, &error)) {
        std::cerr << "Could not create a process for the ELF test image: "
                  << error << "\n";
        return 1;
    }
    if (!runtime.load_process_elf(process_id, image, stack_base, stack_size,
                                  load_info, &error)) {
        std::cerr << "Switch 2 static ELF homebrew loader rejected the image: "
                  << error << "\n";
        (void)runtime.terminate_process(process_id);
        return 1;
    }

    std::uint32_t thread_id = 0U;
    if (!runtime.create_thread(process_id, load_info.entry_point,
            stack_base + stack_size, 32U, 0U, thread_id, &error)) {
        std::cerr << "Could not create the ELF main thread: " << error << "\n";
        (void)runtime.terminate_process(process_id);
        return 1;
    }
    std::uint32_t scheduled_thread = 0U;
    if (!runtime.schedule_next(scheduled_thread, &error) ||
        scheduled_thread != thread_id) {
        std::cerr << "Could not schedule the ELF main thread: " << error << "\n";
        (void)runtime.terminate_process(process_id);
        return 1;
    }

    lucid::kernel::ThreadRunReport run{};
    if (!runtime.run_current(instruction_budget, run, &error)) {
        std::cerr << "The process CPU runner could not start: " << error << "\n";
        (void)runtime.terminate_process(process_id);
        return 1;
    }
    lucid::kernel::ThreadInfo thread_info{};
    if (!runtime.get_thread(thread_id, thread_info)) {
        std::cerr << "The process thread disappeared from the kernel test runtime.\n";
        (void)runtime.terminate_process(process_id);
        return 1;
    }

    std::cout << "Switch 2-target static AArch64 ELF homebrew process runner\n"
              << "Process ID: " << process_id << "\n"
              << "Thread ID: " << thread_id << "\n"
              << "Entry point: 0x" << std::hex << load_info.entry_point << "\n"
              << "Final PC: 0x" << thread_info.context.program_counter << std::dec << "\n"
              << "Loaded segments: " << load_info.loaded_segments << "\n"
              << "ELF image memory: " << load_info.total_memory_bytes << " bytes\n"
              << "Process mapped memory (including stack): "
              << runtime.process_memory_bytes(process_id) << " bytes\n"
              << "Instructions retired: " << run.instructions_executed << "\n"
              << "Stop reason: " << lucid::core::to_string(run.stop_reason) << "\n"
              << "Runner: process-isolated cached A64 interpreter; no native JIT or Horizon OS.\n"
              << "GPU: no guest Ampere emulation; this runner is CPU-only.\n";
    const bool completed = run.instruction_budget_exhausted;
    (void)runtime.terminate_process(process_id);
    if (!completed) {
        std::cerr << "The ELF program stopped before its instruction budget.\n";
        return 1;
    }
    std::cout << "[PASS] static ELF homebrew process reached the bounded instruction budget.\n";
    return 0;
}

int run_compatibility_report(const std::string_view target) {
    using lucid::switchfmt::HardwareTarget;
    if (target == "switch" || target == "all") {
        lucid::switchfmt::write_compatibility_report(
            HardwareTarget::OriginalSwitch, std::cout);
        if (target == "all") std::cout << "\n";
    }
    if (target == "switch2" || target == "all") {
        lucid::switchfmt::write_compatibility_report(
            HardwareTarget::Switch2, std::cout);
    }
    if (target != "switch" && target != "switch2" && target != "all") {
        std::cerr << "Target must be switch, switch2, or all.\n";
        return 2;
    }
    return 0;
}

int run_homebrew(const std::filesystem::path& path,
                 const std::uint64_t instruction_budget) {
    lucid::homebrew::ProgramPackage program;
    std::string error;
    if (!lucid::homebrew::read_program_file(path, program, &error)) {
        std::cerr << "LXP load failed: " << error << "\n";
        return 1;
    }

    const std::uint64_t image_bytes =
        static_cast<std::uint64_t>(program.code.size()) +
        static_cast<std::uint64_t>(program.data.size());
    const std::uint64_t footprint = image_bytes +
        static_cast<std::uint64_t>(program.bss_size) +
        static_cast<std::uint64_t>(program.stack_size) + kLoaderReserve;
    if (footprint > std::numeric_limits<std::uint64_t>::max() -
                        (kPageSize - 1U)) {
        std::cerr << "LXP guest memory size overflows the host address type.\n";
        return 1;
    }
    const std::uint64_t memory_size =
        (footprint + (kPageSize - 1U)) & ~(kPageSize - 1U);
    if (memory_size > lucid::homebrew::MaximumGuestFootprint + kLoaderReserve ||
        memory_size > static_cast<std::uint64_t>(
            std::numeric_limits<std::size_t>::max()) ||
        memory_size > kLowerAddressLimit - program.load_address) {
        std::cerr << "LXP guest memory range exceeds the supported bounded address space.\n";
        return 1;
    }

    lucid::core::Emulator emulator;
    const lucid::core::EmulatorConfig config{
        program.load_address,
        static_cast<std::size_t>(memory_size),
        program.load_address + program.entry_offset
    };
    if (!emulator.initialize(config, &error)) {
        std::cerr << "Could not initialize the LXP guest session: " << error << "\n";
        return 1;
    }

    std::vector<std::uint8_t> image;
    image.reserve(static_cast<std::size_t>(image_bytes));
    image.insert(image.end(), program.code.begin(), program.code.end());
    image.insert(image.end(), program.data.begin(), program.data.end());
    if (!emulator.load_program(program.load_address, image, &error)) {
        std::cerr << "Could not load the LXP image into guest memory: " << error << "\n";
        return 1;
    }
    emulator.cpu_context().sp = program.load_address + memory_size;

    const auto result = emulator.run(instruction_budget);
    if (result != lucid::core::RunResult::InstructionLimitReached) {
        std::cerr << "LXP execution failed: " << lucid::core::to_string(result)
                  << " (last CPU step: "
                  << lucid::core::to_string(emulator.last_step_result()) << ")\n";
        return 1;
    }

    const auto& cpu = emulator.cpu_context();
    std::cout << "[PASS] LXP header, segment bounds, and CRC-32 validated\n"
              << "[PASS] guest memory initialized and program image loaded\n"
              << "[PASS] bounded A64 execution reached its instruction budget\n"
              << "Instructions retired: " << cpu.instructions_retired << "\n"
              << "Program counter: 0x" << std::hex << cpu.program_counter << "\n"
              << "X0: 0x" << cpu.x[0] << "\n"
              << "X1: 0x" << cpu.x[1] << "\n"
              << "Stack pointer: 0x" << cpu.sp << std::dec << "\n"
              << "Session state: " << lucid::core::to_string(emulator.state()) << "\n"
              << "The session is paused at the host instruction budget; no guest OS or console API is present.\n";
    return 0;
}


int run_guest_ipc_demo() {
    using namespace lucid;
    constexpr std::uint64_t code_base = 0x1000U;
    constexpr std::uint64_t name_base = 0x2000U;
    constexpr std::uint64_t request_base = 0x3000U;
    constexpr std::uint64_t response_base = 0x4000U;
    constexpr std::uint64_t stack_base = 0x5000U;
    constexpr std::size_t page_size = 0x1000U;

    kernel::Runtime runtime;
    ipc::ServiceManager services;
    std::string error;
    std::uint32_t process = 0U;
    if (!runtime.create_process("lucid-guest-ipc-demo", process, &error)) {
        std::cerr << "Could not create guest IPC process: " << error << "\n";
        return 1;
    }

    if (!services.register_service("echo", &error) ||
        !services.register_command("echo", 7U,
            [](std::span<const std::uint8_t> input,
               std::vector<std::uint8_t>& output,
               std::uint32_t& result, std::string*) {
                output.assign(input.begin(), input.end());
                result = 0U;
                return true;
            }, &error)) {
        std::cerr << "Could not register guest echo service: " << error << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }
    ipc::KernelIpcBridge bridge(runtime, services);

    if (!runtime.map_process_region(process, code_base, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, name_base, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, request_base, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, response_base, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, stack_base, page_size,
            core::MemoryPermission::ReadWrite, &error)) {
        std::cerr << "Could not map guest IPC buffers: " << error << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    constexpr std::array<std::uint8_t, 4U> service_name{'e','c','h','o'};
    std::array<std::uint8_t, 40U> request{};
    const auto put32 = [&request](const std::size_t offset,
                                  const std::uint32_t value) {
        request[offset] = static_cast<std::uint8_t>(value & 0xFFU);
        request[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
        request[offset + 2U] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
        request[offset + 3U] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
    };
    put32(0U, 4U);                 // HIPC Request command.
    put32(4U, 8U);                 // Eight raw-data words.
    put32(16U, ipc::CmifInputMagic);
    put32(20U, 0U);                // CMIF version.
    put32(24U, 7U);                // Echo method.
    put32(28U, 0x12345678U);       // Request token.
    put32(32U, 0xAABBCCDDU);       // Echo payload.
    put32(36U, 0x01020304U);

    if (!runtime.write_process_memory(process, name_base, service_name, &error) ||
        !runtime.protect_process_region(process, name_base, page_size,
            core::MemoryPermission::Read, &error) ||
        !runtime.write_process_memory(process, request_base, request, &error)) {
        std::cerr << "Could not prepare guest IPC input: " << error << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    constexpr std::array<std::uint32_t, 13U> words{
        0xD2840000U, // MOVZ X0,#0x2000: service-name pointer.
        0xD2800081U, // MOVZ X1,#4: service-name length.
        0xD4000841U, // SVC #0x42: ConnectToService.
        0xAA0003E5U, // MOV X5,X0: preserve session handle.
        0xAA0503E0U, // MOV X0,X5.
        0xD2860001U, // MOVZ X1,#0x3000: request pointer.
        0xD2800502U, // MOVZ X2,#40: request size.
        0xD2880003U, // MOVZ X3,#0x4000: response pointer.
        0xD2801004U, // MOVZ X4,#128: response capacity.
        0xD4000801U, // SVC #0x40: SendSyncRequest.
        0xAA0503E0U, // MOV X0,X5.
        0xD4000821U, // SVC #0x41: CloseSession.
        0x14000000U  // B .
    };
    std::array<std::uint8_t, words.size() * 4U> code{};
    for (std::size_t index = 0U; index < words.size(); ++index) {
        for (std::size_t byte = 0U; byte < 4U; ++byte) {
            code[index * 4U + byte] = static_cast<std::uint8_t>(
                (words[index] >> (byte * 8U)) & 0xFFU);
        }
    }
    if (!runtime.write_process_memory(process, code_base, code, &error) ||
        !runtime.protect_process_region(process, code_base, page_size,
            core::MemoryPermission::Read | core::MemoryPermission::Execute,
            &error)) {
        std::cerr << "Could not prepare guest IPC caller: " << error << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    if (!runtime.create_thread(process, code_base, stack_base + page_size,
            10U, 0U, thread, &error) ||
        !runtime.schedule_next(scheduled, &error) || scheduled != thread) {
        std::cerr << "Could not schedule guest IPC caller: " << error << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    kernel::ThreadRunReport report{};
    kernel::ThreadInfo info{};
    std::array<std::uint8_t, 24U> response{};
    const bool executed =
        runtime.run_current(words.size(), report, &error) &&
        runtime.get_thread(thread, info) &&
        runtime.read_process_memory(process, response_base, response, &error);
    const bool response_valid = executed &&
        report.instructions_executed == words.size() &&
        info.context.x[0] == 0U && info.context.x[1] == response.size() &&
        info.context.system_registers.current_el() == 0U &&
        response[0] == 0x53U && response[1] == 0x46U &&
        response[2] == 0x43U && response[3] == 0x4FU &&
        response[8] == 0U && response[12] == 0x78U &&
        response[13] == 0x56U && response[14] == 0x34U &&
        response[15] == 0x12U && response[16] == 0xDDU &&
        response[17] == 0xCCU && response[20] == 0x04U &&
        runtime.handle_count() == 0U && services.session_count() == 0U;
    if (!response_valid) {
        std::cerr << "Guest HIPC/CMIF round trip failed";
        if (!error.empty()) std::cerr << ": " << error;
        std::cerr << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    std::cout << "Guest HIPC/CMIF service round trip\n"
              << "  Process ID: " << process << "\n"
              << "  Guest instructions retired: " << report.instructions_executed << "\n"
              << "  CMIF response bytes: " << response.size() << "\n"
              << "[PASS] guest SVC opened the echo service and received a process-owned session handle\n"
              << "[PASS] guest SVC parsed HIPC/CMIF, dispatched the command and wrote SFCO into guest memory\n"
              << "[PASS] guest SVC closed the session and released the kernel handle\n"
              << "ABI note: raw-data-only Lucid IPC test ABI; not Horizon service compatibility.\n";
    (void)runtime.terminate_process(process);
    return 0;
}

int run_nso_loader_demo() {
    using namespace lucid;
    constexpr std::uint64_t image_base = 0x100000U;
    constexpr std::uint64_t entry_offset = 0x1000U;
    constexpr std::uint64_t stack_base = 0x80000000U;
    constexpr std::size_t stack_size = 0x1000U;

    std::vector<std::uint8_t> image(0x111U, 0U);
    const auto put32 = [&image](const std::size_t offset,
                                const std::uint32_t value) {
        for (std::size_t byte = 0U; byte < 4U; ++byte)
            image[offset + byte] = static_cast<std::uint8_t>(
                (value >> (byte * 8U)) & 0xFFU);
    };
    image[0] = 'N'; image[1] = 'S'; image[2] = 'O'; image[3] = '0';
    put32(0x0CU, (1U << 0U) | (1U << 3U));
    put32(0x10U, 0x100U); put32(0x14U, 0x1000U); put32(0x18U, 8U);
    put32(0x20U, 0x109U); put32(0x24U, 0x2000U); put32(0x28U, 4U);
    put32(0x30U, 0x10DU); put32(0x34U, 0x3000U); put32(0x38U, 4U);
    put32(0x3CU, 16U);
    put32(0x60U, 9U); put32(0x64U, 4U); put32(0x68U, 4U);

    constexpr std::array<std::uint8_t, 32U> text_hash{
        0xEB,0xDE,0x20,0x67,0x77,0x4B,0xBF,0x04,
        0x17,0xAE,0xEB,0xEC,0xDB,0x12,0xA0,0x78,
        0x3A,0xDC,0x87,0x34,0x0F,0x8E,0x59,0x14,
        0x31,0x52,0x9B,0xCF,0xBF,0x41,0xB2,0xD0
    };
    std::copy(text_hash.begin(), text_hash.end(), image.begin() + 0xA0U);
    image[0x100U] = 0x80U;
    constexpr std::array<std::uint8_t, 8U> text{
        0x40U,0x05U,0x80U,0xD2U, 0x00U,0x00U,0x00U,0x14U
    };
    std::copy(text.begin(), text.end(), image.begin() + 0x101U);
    image[0x109U] = 0x11U; image[0x10AU] = 0x22U;
    image[0x10BU] = 0x33U; image[0x10CU] = 0x44U;
    image[0x10DU] = 0xAAU; image[0x10EU] = 0xBBU;
    image[0x10FU] = 0xCCU; image[0x110U] = 0xDDU;

    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    if (!runtime.create_process("lucid-nso-demo", process, &error)) {
        std::cerr << "Could not create NSO demo process: " << error << "\n";
        return 1;
    }
    switchfmt::NsoLoadInfo info{};
    if (!runtime.load_process_nso(process, image, image_base, entry_offset,
            stack_base, stack_size, info, &error)) {
        std::cerr << "NSO load failed: " << error << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    if (!runtime.create_thread(process, info.entry_point, info.stack_pointer,
            8U, 0U, thread, &error) ||
        !runtime.schedule_next(scheduled, &error) || scheduled != thread) {
        std::cerr << "Could not schedule NSO entry thread: " << error << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    kernel::ThreadRunReport report{};
    kernel::ThreadInfo thread_info{};
    const bool ran = runtime.run_current(2U, report, &error) &&
        runtime.get_thread(thread, thread_info);
    const bool valid = ran && report.instructions_executed == 2U &&
        thread_info.context.x[0] == 42U &&
        thread_info.context.program_counter == info.entry_point + 4U &&
        thread_info.state == kernel::ThreadState::Running;
    if (!valid) {
        std::cerr << "NSO guest execution failed";
        if (!error.empty()) std::cerr << ": " << error;
        std::cerr << "\n";
        (void)runtime.terminate_process(process);
        return 1;
    }

    std::cout << "Plaintext NSO module load + guest execution\n"
              << "  Entry point: 0x" << std::hex << info.entry_point << std::dec << "\n"
              << "  Loaded segments: " << info.loaded_segments << "\n"
              << "  NSO image bytes: " << info.image_memory_bytes << "\n"
              << "  BSS bytes: 16\n"
              << "  Guest X0: " << thread_info.context.x[0] << "\n"
              << "[PASS] text section decompressed from an NSO LZ4 block\n"
              << "[PASS] flagged NSO text SHA-256 verified\n"
              << "[PASS] text/rodata/data/BSS mapped into a process-owned address space\n"
              << "[PASS] guest A64 instructions executed through the process runtime\n"
              << "Limit: ZBIC/Zstandard, MOD0 relocation, imports and Horizon launch metadata are not implemented.\n";
    (void)runtime.terminate_process(process);
    return 0;
}

int run_nro_process_demo() {
    using namespace lucid;
    constexpr std::uint64_t image_base = 0x10000000U;
    constexpr std::uint64_t stack_base = 0x80000000U;
    constexpr std::size_t stack_size = 0x1000U;

    // Synthetic NRO0: direct B entry stub, an eight-byte text segment,
    // empty rodata/data, and a zero-filled BSS reservation.
    std::vector<std::uint8_t> image(0x88U, 0U);
    const auto put32 = [&image](const std::size_t offset,
                                const std::uint32_t value) {
        for (std::size_t byte = 0U; byte < 4U; ++byte)
            image[offset + byte] = static_cast<std::uint8_t>(
                (value >> (byte * 8U)) & 0xFFU);
    };
    put32(0x00U, 0x14000020U); // B +0x80 into .text.
    image[0x10U] = 'N'; image[0x11U] = 'R';
    image[0x12U] = 'O'; image[0x13U] = '0';
    put32(0x14U, 0U);
    put32(0x18U, static_cast<std::uint32_t>(image.size()));
    put32(0x1CU, 0U);
    put32(0x20U, 0x80U); put32(0x24U, 8U);
    put32(0x28U, 0x88U); put32(0x2CU, 0U);
    put32(0x30U, 0x88U); put32(0x34U, 0U);
    put32(0x38U, 0x100U);
    constexpr std::array<std::uint8_t, 8U> text{
        0x40U,0x05U,0x80U,0xD2U, // MOVZ X0,#42
        0x00U,0x00U,0x00U,0x14U  // B .
    };
    std::copy(text.begin(), text.end(), image.begin() + 0x80U);

    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    if (!runtime.create_process("lucid-nro-process-demo", process, &error)) {
        std::cerr << "Could not create NRO process: " << error << "\n";
        return 1;
    }
    const auto cleanup = [&runtime, process]() {
        std::string ignored;
        (void)runtime.terminate_process(process, &ignored);
    };

    switchfmt::NroLoadInfo info{};
    if (!runtime.load_process_nro(process, image, image_base,
            stack_base, stack_size, info, &error)) {
        std::cerr << "Could not load NRO into process runtime: " << error << "\n";
        cleanup();
        return 1;
    }

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    if (!runtime.create_thread(process, info.entry_point, info.stack_pointer,
            8U, 0U, thread, &error) ||
        !runtime.schedule_next(scheduled, &error) || scheduled != thread) {
        std::cerr << "Could not schedule NRO entry thread: " << error << "\n";
        cleanup();
        return 1;
    }

    kernel::ThreadRunReport report{};
    kernel::ThreadInfo thread_info{};
    std::array<std::uint8_t, 1U> byte{0U};
    const bool ran = runtime.run_current(2U, report, &error) &&
        runtime.get_thread(thread, thread_info);
    const bool permissions =
        !runtime.write_process_memory(process, info.text_address, byte, nullptr) &&
        runtime.write_process_memory(process, info.bss_address, byte, nullptr);
    const bool valid = ran && permissions &&
        report.instructions_executed == 2U &&
        thread_info.context.x[0] == 42U &&
        thread_info.context.program_counter == info.entry_point + 4U &&
        thread_info.state == kernel::ThreadState::Running;
    if (!valid) {
        std::cerr << "NRO process execution did not match the expected state";
        if (!error.empty()) std::cerr << ": " << error;
        std::cerr << "\n";
        cleanup();
        return 1;
    }

    std::cout << "NRO process loader + guest execution\n"
              << "  Image base: 0x" << std::hex << info.image_base << std::dec << "\n"
              << "  Entry point: 0x" << std::hex << info.entry_point << std::dec << "\n"
              << "  BSS bytes: 256\n"
              << "  Relocations applied: " << info.relocations_applied << "\n"
              << "  Guest X0: " << thread_info.context.x[0] << "\n"
              << "[PASS] NRO text and BSS are mapped into process-owned memory\n"
              << "[PASS] text is read/execute and BSS is read/write\n"
              << "[PASS] guest A64 code executed through the process scheduler and block cache\n"
              << "Limit: classic plaintext NRO0, direct B entry stub and relative MOD0 relocations only; no Horizon launch ABI.\n";
    cleanup();
    return 0;
}

int run_guest_process_demo() {
    using namespace lucid;
    constexpr std::uint64_t parent_code = 0x1000U;
    constexpr std::uint64_t child_elf = 0x2000U;
    constexpr std::uint64_t child_name = 0x3000U;
    constexpr std::uint64_t parent_stack = 0x4000U;
    constexpr std::uint64_t child_stack = 0x7000U;
    constexpr std::size_t page_size = 0x1000U;

    kernel::Runtime runtime;
    std::string error;
    std::uint32_t parent_process = 0U;
    if (!runtime.create_process("lucid-parent", parent_process, &error)) {
        std::cerr << "Could not create parent process: " << error << "\n";
        return 1;
    }
    const auto cleanup = [&runtime, parent_process]() {
        std::string ignored;
        (void)runtime.terminate_process(parent_process, &ignored);
    };
    if (!runtime.map_process_region(parent_process, parent_code, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(parent_process, child_elf, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(parent_process, child_name, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(parent_process, parent_stack, page_size,
            core::MemoryPermission::ReadWrite, &error)) {
        std::cerr << "Could not map parent process memory: " << error << "\n";
        cleanup();
        return 1;
    }

    std::vector<std::uint8_t> elf(0x104U, 0U);
    const auto put16 = [&elf](const std::size_t offset,
                              const std::uint16_t value) {
        elf[offset] = static_cast<std::uint8_t>(value & 0xFFU);
        elf[offset + 1U] = static_cast<std::uint8_t>(value >> 8U);
    };
    const auto put32 = [&elf](const std::size_t offset,
                              const std::uint32_t value) {
        for (std::size_t byte = 0U; byte < 4U; ++byte)
            elf[offset + byte] = static_cast<std::uint8_t>(
                (value >> (byte * 8U)) & 0xFFU);
    };
    const auto put64 = [&elf](const std::size_t offset,
                              const std::uint64_t value) {
        for (std::size_t byte = 0U; byte < 8U; ++byte)
            elf[offset + byte] = static_cast<std::uint8_t>(
                (value >> (byte * 8U)) & 0xFFU);
    };
    elf[0] = 0x7FU; elf[1] = 'E'; elf[2] = 'L'; elf[3] = 'F';
    elf[4] = 2U; elf[5] = 1U; elf[6] = 1U;
    put16(16U, 2U); put16(18U, 183U); put32(20U, 1U);
    put64(24U, 0x100000U); put64(32U, 64U);
    put16(52U, 64U); put16(54U, 56U); put16(56U, 1U);
    put32(64U, 1U); put32(68U, 5U); put64(72U, 0x100U);
    put64(80U, 0x100000U); put64(88U, 0x100000U);
    put64(96U, 4U); put64(104U, 16U); put64(112U, 0x100U);
    elf[0x100U] = 0x40U; elf[0x101U] = 0x05U;
    elf[0x102U] = 0x80U; elf[0x103U] = 0xD2U; // MOVZ X0,#42.
    constexpr std::array<std::uint8_t, 5U> name{'c','h','i','l','d'};

    constexpr std::array<std::uint32_t, 11U> parent_words{
        0xD2840000U, // MOVZ X0,#0x2000: child ELF pointer.
        0xD2802081U, // MOVZ X1,#0x104: ELF size.
        0xD28E0002U, // MOVZ X2,#0x7000: child stack base.
        0xD2820003U, // MOVZ X3,#0x1000: child stack size.
        0xD2860004U, // MOVZ X4,#0x3000: child process name.
        0xD28000A5U, // MOVZ X5,#5: name length.
        0xD2800026U, // MOVZ X6,#1: initial priority.
        0xD4000E21U, // SVC #0x71: Lucid CreateProcess.
        0xAA0003E8U, // MOV X8,X0: preserve child process ID.
        0xAA0103E9U, // MOV X9,X1: preserve child thread ID.
        0xD4000081U  // SVC #0x04: YieldThread.
    };
    std::array<std::uint8_t, parent_words.size() * 4U> code{};
    for (std::size_t index = 0U; index < parent_words.size(); ++index) {
        for (std::size_t byte = 0U; byte < 4U; ++byte) {
            code[index * 4U + byte] = static_cast<std::uint8_t>(
                (parent_words[index] >> (byte * 8U)) & 0xFFU);
        }
    }
    if (!runtime.write_process_memory(parent_process, child_elf, elf, &error) ||
        !runtime.write_process_memory(parent_process, child_name, name, &error) ||
        !runtime.write_process_memory(parent_process, parent_code, code, &error) ||
        !runtime.protect_process_region(parent_process, parent_code, page_size,
            core::MemoryPermission::Read | core::MemoryPermission::Execute, &error) ||
        !runtime.protect_process_region(parent_process, child_name, page_size,
            core::MemoryPermission::Read, &error)) {
        std::cerr << "Could not prepare parent ELF and CreateProcess code: " << error << "\n";
        cleanup();
        return 1;
    }

    std::uint32_t parent_thread = 0U;
    std::uint32_t scheduled = 0U;
    if (!runtime.create_thread(parent_process, parent_code,
            parent_stack + page_size, 5U, 0U, parent_thread, &error) ||
        !runtime.schedule_next(scheduled, &error) || scheduled != parent_thread) {
        std::cerr << "Could not schedule parent process thread: " << error << "\n";
        cleanup();
        return 1;
    }

    kernel::ThreadRunReport parent_report{};
    kernel::ThreadInfo parent_info{};
    if (!runtime.run_current(parent_words.size(), parent_report, &error) ||
        !runtime.get_thread(parent_thread, parent_info)) {
        std::cerr << "Guest CreateProcess failed: " << error << "\n";
        cleanup();
        return 1;
    }
    const auto child_process_id =
        static_cast<std::uint32_t>(parent_info.context.x[8]);
    const auto child_thread_id =
        static_cast<std::uint32_t>(parent_info.context.x[9]);
    kernel::ProcessInfo child_process_info{};
    kernel::ThreadInfo child_thread_info{};
    const bool created =
        child_process_id != 0U && child_thread_id != 0U &&
        runtime.get_process(child_process_id, child_process_info) &&
        child_process_info.name == "child" &&
        runtime.get_thread(child_thread_id, child_thread_info) &&
        child_thread_info.process_id == child_process_id &&
        child_thread_info.state == kernel::ThreadState::Running &&
        child_thread_info.context.program_counter == 0x100000U &&
        runtime.current_thread_id() == child_thread_id;
    if (!created) {
        std::cerr << "Guest-created child process was not dispatched: " << error << "\n";
        cleanup();
        return 1;
    }

    std::array<std::uint8_t, 4U> child_bytes{}, parent_probe{};
    const bool isolated =
        runtime.read_process_memory(child_process_id, 0x100000U,
            child_bytes, &error) &&
        !runtime.read_process_memory(parent_process, 0x100000U,
            parent_probe, nullptr);
    kernel::ThreadRunReport child_report{};
    const bool ran = isolated &&
        runtime.run_current(1U, child_report, &error) &&
        runtime.get_thread(child_thread_id, child_thread_info) &&
        child_thread_info.context.x[0] == 42U;
    if (!ran) {
        std::cerr << "Child process execution or address-space isolation failed: " << error << "\n";
        cleanup();
        return 1;
    }

    std::cout << "Guest CreateProcess + isolated ELF execution\n"
              << "  Parent process ID: " << parent_process << "\n"
              << "  Child process ID: " << child_process_id << "\n"
              << "  Child main thread ID: " << child_thread_id << "\n"
              << "  Child guest X0: " << child_thread_info.context.x[0] << "\n"
              << "[PASS] guest SVC created a new process from a static ELF in parent memory\n"
              << "[PASS] child received its own address space, stack and main thread\n"
              << "[PASS] scheduler handed control to the child process\n"
              << "[PASS] child memory is isolated from the parent\n"
              << "ABI note: Lucid-private in-memory ELF process creation; not Horizon launch compatibility.\n";
    cleanup();
    std::string ignored;
    (void)runtime.terminate_process(child_process_id, &ignored);
    return 0;
}

int run_guest_thread_demo() {
    using namespace lucid;
    constexpr std::uint64_t parent_code = 0x1000U;
    constexpr std::uint64_t child_code = 0x2000U;
    constexpr std::uint64_t parent_stack = 0x3000U;
    constexpr std::uint64_t child_stack = 0x4000U;
    constexpr std::size_t page_size = 0x1000U;

    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    if (!runtime.create_process("lucid-guest-thread-demo", process, &error)) {
        std::cerr << "Could not create guest thread demo process: " << error << "\n";
        return 1;
    }
    const auto cleanup = [&runtime, process]() {
        std::string ignored;
        (void)runtime.terminate_process(process, &ignored);
    };
    if (!runtime.map_process_region(process, parent_code, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, child_code, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, parent_stack, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, child_stack, page_size,
            core::MemoryPermission::ReadWrite, &error)) {
        std::cerr << "Could not map guest thread demo memory: " << error << "\n";
        cleanup();
        return 1;
    }

    constexpr std::array<std::uint32_t, 7U> parent_words{
        0xD2840000U, // MOVZ X0,#0x2000: child entry.
        0xD2800541U, // MOVZ X1,#42: child argument.
        0xD28A0002U, // MOVZ X2,#0x5000: child stack top.
        0xD2800023U, // MOVZ X3,#1: child priority.
        0xD4000E01U, // SVC #0x70: Lucid CreateThread.
        0xAA0003E5U, // MOV X5,X0: preserve child ID.
        0xD4000081U  // SVC #0x04: YieldThread.
    };
    constexpr std::array<std::uint32_t, 2U> child_words{
        0x91000400U, // ADD X0,X0,#1.
        0x14000000U  // B .
    };
    const auto encode_words = [](const auto& words) {
        std::vector<std::uint8_t> bytes(words.size() * 4U);
        for (std::size_t index = 0U; index < words.size(); ++index) {
            for (std::size_t byte = 0U; byte < 4U; ++byte) {
                bytes[index * 4U + byte] = static_cast<std::uint8_t>(
                    (words[index] >> (byte * 8U)) & 0xFFU);
            }
        }
        return bytes;
    };
    const auto parent_bytes = encode_words(parent_words);
    const auto child_bytes = encode_words(child_words);
    if (!runtime.write_process_memory(process, parent_code, parent_bytes, &error) ||
        !runtime.write_process_memory(process, child_code, child_bytes, &error) ||
        !runtime.protect_process_region(process, parent_code, page_size,
            core::MemoryPermission::Read | core::MemoryPermission::Execute, &error) ||
        !runtime.protect_process_region(process, child_code, page_size,
            core::MemoryPermission::Read | core::MemoryPermission::Execute, &error)) {
        std::cerr << "Could not prepare guest thread demo code: " << error << "\n";
        cleanup();
        return 1;
    }

    std::uint32_t parent_thread = 0U;
    std::uint32_t scheduled = 0U;
    if (!runtime.create_thread(process, parent_code, parent_stack + page_size,
            5U, 0U, parent_thread, &error) ||
        !runtime.schedule_next(scheduled, &error) || scheduled != parent_thread) {
        std::cerr << "Could not schedule guest thread demo parent: " << error << "\n";
        cleanup();
        return 1;
    }

    kernel::ThreadRunReport parent_report{};
    kernel::ThreadInfo parent_info{};
    if (!runtime.run_current(parent_words.size(), parent_report, &error) ||
        !runtime.get_thread(parent_thread, parent_info)) {
        std::cerr << "Guest CreateThread/YieldThread failed: " << error << "\n";
        cleanup();
        return 1;
    }
    const std::uint32_t child_thread =
        static_cast<std::uint32_t>(parent_info.context.x[5]);
    kernel::ThreadInfo child_info{};
    kernel::ThreadRunReport child_report{};
    const bool ran_child = child_thread != 0U &&
        runtime.current_thread_id() == child_thread &&
        runtime.get_thread(child_thread, child_info) &&
        runtime.run_current(child_words.size(), child_report, &error) &&
        runtime.get_thread(child_thread, child_info);
    const bool valid = ran_child &&
        parent_info.state == kernel::ThreadState::Ready &&
        child_info.state == kernel::ThreadState::Running &&
        child_info.context.sp == child_stack + page_size &&
        child_info.context.x[0] == 43U &&
        child_report.instructions_executed == child_words.size();
    if (!valid) {
        std::cerr << "Guest child thread did not execute as expected";
        if (!error.empty()) std::cerr << ": " << error;
        std::cerr << "\n";
        cleanup();
        return 1;
    }

    std::cout << "Guest CreateThread + scheduler handoff\n"
              << "  Process ID: " << process << "\n"
              << "  Parent thread ID: " << parent_thread << "\n"
              << "  Child thread ID: " << child_thread << "\n"
              << "  Child argument result (X0): " << child_info.context.x[0] << "\n"
              << "  Parent instructions: " << parent_report.instructions_executed << "\n"
              << "  Child instructions: " << child_report.instructions_executed << "\n"
              << "[PASS] guest SVC created a child with its own entry point, stack, argument and priority\n"
              << "[PASS] parent YieldThread handed control to the higher-priority child\n"
              << "[PASS] child A64 instructions executed through the process runtime\n"
              << "ABI note: Lucid-private guest thread ABI; not Horizon thread creation compatibility.\n";
    cleanup();
    return 0;
}

int run_guest_kernel_svc_demo() {
    using namespace lucid;
    constexpr std::uint64_t code_base = 0x10000U;
    constexpr std::uint64_t stack_base = 0x20000U;
    constexpr std::size_t page_size = 0x1000U;

    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    if (!runtime.create_process("lucid-guest-svc-demo", process, &error)) {
        std::cerr << "Could not create guest SVC demo process: " << error << "\n";
        return 1;
    }

    const auto cleanup = [&runtime, process]() {
        std::string ignored;
        (void)runtime.terminate_process(process, &ignored);
    };
    if (!runtime.map_process_region(process, code_base, page_size,
            core::MemoryPermission::ReadWrite, &error) ||
        !runtime.map_process_region(process, stack_base, page_size,
            core::MemoryPermission::ReadWrite, &error)) {
        std::cerr << "Could not map guest process memory: " << error << "\n";
        cleanup();
        return 1;
    }

    // SVC #2 -> X0=process ID; MOV X1,X0; SVC #3 -> X0=thread ID;
    // MOV X2,X0; SVC #0x1E -> X0=virtual ticks; B .
    constexpr std::array<std::uint32_t, 6U> words{
        0xD4000041U, 0xAA0003E1U, 0xD4000061U,
        0xAA0003E2U, 0xD40003C1U, 0x14000000U
    };
    std::array<std::uint8_t, words.size() * 4U> code{};
    for (std::size_t index = 0U; index < words.size(); ++index) {
        for (std::size_t byte = 0U; byte < 4U; ++byte) {
            code[index * 4U + byte] = static_cast<std::uint8_t>(
                (words[index] >> (byte * 8U)) & 0xFFU);
        }
    }
    if (!runtime.write_process_memory(process, code_base, code, &error) ||
        !runtime.protect_process_region(process, code_base, page_size,
            core::MemoryPermission::Read | core::MemoryPermission::Execute,
            &error)) {
        std::cerr << "Could not prepare guest SVC test code: " << error << "\n";
        cleanup();
        return 1;
    }

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    if (!runtime.create_thread(process, code_base, stack_base + page_size,
            16U, 0U, thread, &error) ||
        !runtime.schedule_next(scheduled, &error) || scheduled != thread) {
        std::cerr << "Could not schedule guest SVC demo thread: " << error << "\n";
        cleanup();
        return 1;
    }

    kernel::ThreadRunReport report{};
    if (!runtime.run_current(words.size(), report, &error)) {
        std::cerr << "Guest SVC execution failed: " << error << "\n";
        cleanup();
        return 1;
    }
    kernel::ThreadInfo info{};
    const bool valid = runtime.get_thread(thread, info) &&
        report.instructions_executed == words.size() &&
        report.instruction_budget_exhausted &&
        info.context.x[0] == words.size() - 1U &&
        info.context.x[1] == process &&
        info.context.x[2] == thread &&
        info.state == kernel::ThreadState::Running;
    if (!valid) {
        std::cerr << "Guest SVC demo produced an unexpected CPU or scheduler state.\n";
        cleanup();
        return 1;
    }

    std::cout << "Guest process execution + Lucid SVC integration\n"
              << "  Process ID (X1): " << info.context.x[1] << "\n"
              << "  Thread ID  (X2): " << info.context.x[2] << "\n"
              << "  Virtual tick(X0): " << info.context.x[0] << "\n"
              << "  Instructions retired: " << report.instructions_executed << "\n"
              << "[PASS] guest SVC enters the kernel runtime and returns to EL0\n"
              << "[PASS] process and thread identity queries use the scheduled guest context\n"
              << "[PASS] virtual ticks advance from retired guest instructions\n"
              << "ABI note: this is Lucid's private test ABI, not Horizon OS or Switch compatibility.\n";
    cleanup();
    return 0;
}

void wait_for_menu_enter() {
    std::cout << "\nPress Enter to return to the launcher...";
    std::string ignored;
    (void)std::getline(std::cin, ignored);
}

int run_interactive_menu() {
    const std::filesystem::path sample_path{"lucid_sample.lxp"};
    std::cout << "==============================================\n"
              << "             LucidSwitch2 " << kVersion << "\n"
              << "             Interactive Launcher\n"
              << "==============================================\n"
              << "This is an experimental emulator research build.\n"
              << "It does NOT currently launch retail Switch or Switch 2 games.\n"
              << "Choose a working diagnostic or demo below.\n";

    for (;;) {
        std::cout << "\n"
                  << "  1. Run emulator self-check\n"
                  << "  2. Run eight-core Switch 2 CPU demo\n"
                  << "  3. Run graphics renderer demo\n"
                  << "  4. Check GPU/Vulkan support\n"
                  << "  5. Show Switch and Switch 2 compatibility status\n"
                  << "  6. Create and run the built-in homebrew test program\n"
                  << "  7. Run guest process/thread SVC integration demo\n"
                  << "  8. Run guest HIPC/CMIF IPC round-trip demo\n"
                  << "  9. Load and execute the synthetic NSO module\n"
                  << "  10. Load an NRO into the guest process runtime\n"
                  << "  11. Run guest thread creation and scheduling demo\n"
                  << "  12. Run guest process creation and isolated ELF demo\n"
                  << "  0. Exit\n"
                  << "\nSelect an option: " << std::flush;

        std::string choice;
        if (!std::getline(std::cin, choice)) {
            std::cout << "\nInput closed. Exiting LucidSwitch2.\n";
            return 0;
        }

        int result = 0;
        if (choice == "0" || choice == "q" || choice == "Q") {
            std::cout << "Exiting LucidSwitch2.\n";
            return 0;
        } else if (choice == "1") {
            result = run_synthetic_demo(true);
        } else if (choice == "2") {
            result = run_switch2_cpu_demo();
        } else if (choice == "3") {
            result = run_graphics_demo(false, false);
        } else if (choice == "4") {
            result = run_gpu_info();
        } else if (choice == "5") {
            result = run_compatibility_report("all");
        } else if (choice == "6") {
            result = create_homebrew_sample(sample_path);
            if (result == 0) result = run_homebrew(sample_path, 3U);
        } else if (choice == "7") {
            result = run_guest_kernel_svc_demo();
        } else if (choice == "8") {
            result = run_guest_ipc_demo();
        } else if (choice == "9") {
            result = run_nso_loader_demo();
        } else if (choice == "10") {
            result = run_nro_process_demo();
        } else if (choice == "11") {
            result = run_guest_thread_demo();
        } else if (choice == "12") {
            result = run_guest_process_demo();
        } else {
            std::cout << "Unknown selection. Enter a number from 0 to 12.\n";
            continue;
        }

        if (result != 0) {
            std::cout << "\nThe selected operation ended with exit code "
                      << result << ". See the error above.\n";
        }
        wait_for_menu_enter();
    }
}

} // namespace

int main(int argc, char* argv[]) {
    if (argc < 2) return run_interactive_menu();
    const std::string command = argv[1];
    if (command == "--menu" || command == "--interactive")
        return run_interactive_menu();
    if (command == "--help" || command == "-h") {
        print_help();
        return 0;
    }
    if (command == "--version") {
        std::cout << "LucidSwitch2 " << kVersion << "\n";
        return 0;
    }
    if (command == "--self-test") return run_synthetic_demo(true);
    if (command == "--run") return run_synthetic_demo(false);
    if (command == "--gpu-info") return run_gpu_info();
    if (command == "--switch2-cpu-demo") return run_switch2_cpu_demo();
    if (command == "--kernel-svc-demo") return run_guest_kernel_svc_demo();
    if (command == "--guest-ipc-demo") return run_guest_ipc_demo();
    if (command == "--nso-loader-demo") return run_nso_loader_demo();
    if (command == "--nro-process-demo") return run_nro_process_demo();
    if (command == "--guest-thread-demo") return run_guest_thread_demo();
    if (command == "--guest-process-demo") return run_guest_process_demo();
    if (command == "--graphics-demo") {
        bool use_window = false;
        bool force_vulkan = false;
        for (int index = 2; index < argc; ++index) {
            const std::string option = argv[index];
            if (option == "--window") use_window = true;
            else if (option == "--vulkan") force_vulkan = true;
            else {
                std::cerr << "Unknown graphics-demo option: " << option << "\n";
                return 2;
            }
        }
        return run_graphics_demo(use_window, force_vulkan);
    }
    if (command == "--create-homebrew-sample") {
        if (argc != 3) {
            std::cerr << "Usage: --create-homebrew-sample <output.lxp>\n";
            return 2;
        }
        return create_homebrew_sample(argv[2]);
    }
    if (command == "--inspect-homebrew") {
        if (argc != 3) {
            std::cerr << "Usage: --inspect-homebrew <program.lxp>\n";
            return 2;
        }
        return inspect_homebrew(argv[2]);
    }
    if (command == "--inspect-nsp") {
        if (argc != 3) {
            std::cerr << "Usage: --inspect-nsp <game.nsp>\n";
            return 2;
        }
        return inspect_nsp_package(argv[2]);
    }
    if (command == "--inspect-switch-executable") {
        if (argc != 3) {
            std::cerr << "Usage: --inspect-switch-executable <program.nro|program.nso>\n";
            return 2;
        }
        return inspect_switch_executable(argv[2]);
    }
    if (command == "--compat-report") {
        if (argc != 3) {
            std::cerr << "Usage: --compat-report <switch|switch2|all>\n";
            return 2;
        }
        return run_compatibility_report(argv[2]);
    }
    if (command == "--run-switch2-elf") {
        if (argc != 3 && argc != 4) {
            std::cerr << "Usage: --run-switch2-elf <homebrew.elf> [instruction-budget]\n";
            return 2;
        }
        std::uint64_t budget = kDefaultHomebrewBudget;
        if (argc == 4 && !parse_instruction_budget(argv[3], budget)) {
            std::cerr << "Instruction budget must be between 1 and "
                      << kMaximumHomebrewBudget << ".\n";
            return 2;
        }
        return run_switch2_elf_homebrew(argv[2], budget);
    }
    if (command == "--run-nro") {
        if (argc < 3 || argc > 4) {
            std::cerr << "Usage: --run-nro <homebrew.nro> [instruction-budget]\n";
            return 2;
        }
        std::uint64_t budget = lucid::switchfmt::DefaultNroInstructionBudget;
        if (argc == 4 && !parse_instruction_budget(argv[3], budget)) {
            std::cerr << "Instruction budget must be between 1 and "
                      << lucid::switchfmt::MaximumNroInstructionBudget << ".\n";
            return 2;
        }
        return run_nro_homebrew(argv[2], budget);
    }
    if (command == "--run-homebrew") {
        if (argc < 3 || argc > 4) {
            std::cerr << "Usage: --run-homebrew <program.lxp> [instruction-budget]\n";
            return 2;
        }
        std::uint64_t budget = kDefaultHomebrewBudget;
        if (argc == 4 && !parse_instruction_budget(argv[3], budget)) {
            std::cerr << "Instruction budget must be between 1 and "
                      << kMaximumHomebrewBudget << ".\n";
            return 2;
        }
        return run_homebrew(argv[2], budget);
    }
    std::cerr << "Unknown option: " << command << "\n\n";
    print_help();
    return 1;
}
