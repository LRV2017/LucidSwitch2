# LucidSwitch2

An experimental, clean-room emulator research project focused on building a lawful and testable foundation for studying modern console software and hardware interfaces.

> Status: early development. LucidSwitch2 has a bounded A64 execution loop, a permission-aware memory bus, a limited stage-1 MMU descriptor walker with a TLB, selected exception/device models, a CPU reference renderer, an optional native Vulkan shader pipeline, and an original homebrew test-program container. It does not emulate Nintendo Switch 2 hardware, load commercial Switch 2 games, or provide playable compatibility.

## Project principles

- Clean-room implementation: original code and independently authored documentation only.
- No bundled copyrighted material: no console firmware, encryption keys, game images, SDK files, leaked materials, or proprietary assets.
- User-supplied files stay local: future support must require users to provide lawfully obtained files themselves.
- Small, testable steps: each subsystem should have isolated tests and documented evidence before compatibility is claimed.
- No compatibility claims without proof: an interface is not evidence of hardware support.

## Current foundation

- GPU memory mapping foundation: sparse 4 KiB GPU virtual mappings onto shared guest physical memory, permissions, exact unmap/protect, cross-page reads/writes and aliasing; this is generic GPU MMU infrastructure, not the Switch 2 Tegra GPU MMU.

- Switch 2 static homebrew process test path: bounded ELF64 little-endian AArch64 `ET_EXEC` segments are loaded into an isolated process address space, paired with a stack and main thread, scheduled, and executed through the process-local cached A64 interpreter. `lucidswitch2 --run-switch2-elf <homebrew.elf> [instruction-budget]` exercises that path; it is still not a Horizon process launcher or Nintendo retail package loader.
- Guest kernel foundation: a cooperative process/thread table now gives each process a separate 512 MiB-bounded checked address space and runs threads against their owning memory using process-local code caches. It preserves contexts across budgets, marks CPU-faulted threads, and releases owned mutexes on thread exit. This is not Horizon.
- Device I/O foundations: a synchronized eight-slot controller snapshot hub and a 16-channel signed-16-bit stereo PCM mixer with Q15 gain and saturation. No native device discovery or console DSP emulation is claimed yet.

- C++20 / CMake project with cross-platform CI for Windows, Linux, and macOS.
- Checked memory regions with read, write, and execute permissions.
- CPU context with 31 general-purpose registers, 32 modeled 128-bit SIMD/FP registers, SP, PC, retired-instruction count, and NZCV flags.
- Bounded emulator execution loop with program loading, pause-on-budget, resume, stop, and explicit CPU fault reporting.
- AArch64 LSE atomics: byte/halfword/word/doubleword LDADD, LDCLR, LDEOR, LDSET, LDSMAX, LDSMIN, LDUMAX, LDUMIN and SWP; host-side read-modify-write is serialized and invalidates exclusive reservations. CAS/CASA/CASL/CASAL support is included for byte/halfword/word/doubleword comparisons, plus CASP/CASPA/CASPL/CASPAL for aligned pairs of words or doublewords. Full ARM cache/ordering behavior remains unsupported.
- Initial Advanced SIMD/NEON subset: integer-vector ADD/SUB with B/H/S/D lanes and 64/128-bit arrangements, plus vector AND/ORR/EOR; most vector memory, lane, comparison, permutation, crypto and vector-FP operations remain unsupported. See [docs/advsimd-integer-subset.md](docs/advsimd-integer-subset.md).
- CPU execution optimization: a generation-aware A64 basic-block cache avoids repeated instruction fetch for unchanged blocks and invalidates cached code after backing-memory writes; execution still uses the interpreter and is not native JIT. See [docs/a64-block-cache.md](docs/a64-block-cache.md) and [docs/switch2-elf-homebrew.md](docs/switch2-elf-homebrew.md).
- Expanded but incomplete A64 interpreter: MOVN/MOVZ/MOVK, ADR/ADRP, logical immediates, conditional selects, ADC/ADCS, SBC/SBCS, UDIV/SDIV, variable shifts, MADD/MSUB, linked branches, PC-relative literal loads, scalar S/D FMOV and FADD/FSUB/FMUL/FDIV, NZCV updates, common branches, unsigned-offset, unscaled/pre/post-index and register-offset scalar LDR/STR, signed loads, integer pair LDP/STP, and selected MRS/MSR system-register accesses.
- Translation-aware CPU memory facade: instruction fetches and data accesses pass through the stage-1 walker and TLB; emulator sessions build a synthetic identity map using L1 1 GiB block descriptors.
- Limited ARM stage-1 support: 4 KiB granule, 48-bit lower VA / 48-bit PA, TTBR0_EL1, L0-L3 walks, L1/L2 blocks, L3 pages, access-flag and EL1 permission checks, and explicit TLB invalidation.
- Limited exception model: EL0/EL1 state, SVC entry, EL1 vector routing, SPSR_EL1/ELR_EL1 save-and-restore, ERET, and deterministic timer-driven IRQ delivery.
- Initial EL0 syscall dispatch: SVC 0x10 returns virtual processor 0; SVC 0x1E returns deterministic emulator ticks. Other SVCs still route to the guest exception vector; this is not a Horizon syscall ABI.
- Graphics pipeline foundation: indexed geometry, triangle rasterization, color/depth attachments, texture resources with nearest/linear sampling, and validated guest GPU commands.
- Phase 7 native graphics execution: an optional Vulkan vertex/fragment pipeline with GPU vertex/index buffers, device-local sampled texture images, descriptor sets, depth-tested rendering, off-screen readback, and an SDL2 Vulkan swapchain presentation path.
- Phase 6 homebrew test environment: a bounded LXP package reader/writer, metadata inspection, CRC-32 validation, safe segment sizing, an instruction-budgeted runner, and an original A64 register demo.
- Phase 8 compatibility research foundation: separate original-Switch and Switch 2 architecture profiles, a plaintext NRO0/NSO0 metadata inspector, and target-specific compatibility-gap reports. The separate original-Switch NSO loader now decodes bounded LZ4 sections, verifies flagged SHA-256 segment hashes, maps text/rodata/data with W^X permissions, reserves BSS, and loads the module into a process-owned address space; ZBIC/Zstandard, dynamic relocations/imports, and Horizon launch metadata remain unsupported. See [docs/nso-loader.md](docs/nso-loader.md).
- Phase 9 restricted homebrew execution prototype: the standalone NRO runner and the process-owned NRO loader accept plaintext, uncompressed original-Switch NROs with a direct entry branch and a small MOD0-relative relocation subset (RELA/RELR relative relocations only). The process loader maps text RX, rodata R, data RW and BSS RW, then schedules the guest entry through the kernel runtime. The legacy standalone runner retains its coarse RWX mapping. See [docs/nro-process-loader.md](docs/nro-process-loader.md).
- NSP package import: a read-only PFS0 directory parser that validates package metadata and lists NCA, ticket, certificate, and other entries without reading/decrypting NCA content.
- Phase 10 initial CPU expansion: 32 modeled 128-bit FP/SIMD registers and scalar single/double FMOV, FADD, FSUB, FMUL, and FDIV instructions.
- Phase 12 initial Advanced SIMD expansion: integer vector ADD/SUB and vector AND/ORR/EOR for selected 64/128-bit arrangements. This is only a small NEON subset; most vector instructions remain unsupported. See [docs/advsimd-integer-subset.md](docs/advsimd-integer-subset.md).
- Phase 11 CPU expansion: MOVN, ADR/ADRP, logical-immediate decoding, CSEL-family instructions, integer division, variable shifts, multiply-accumulate, and link-register branches. This remains a partial integer core.
- Kernel runtime foundation: bounded guest process/thread lifecycle, priority-based cooperative scheduling, wait/wake, and process-owned typed handles. Guest A64 SVCs reach the private runtime for static-ELF child-process creation, guest thread creation/exit/identity/yield, virtual processor/tick queries, event/semaphore/mutex operations, and process memory map/protect/unmap. Guest-created processes receive separate address spaces, a loaded ELF image, stack and main thread; guest-created threads receive validated entries, writable stacks, arguments and priorities. These are Lucid-private test calls, not Horizon syscall numbers or a Horizon kernel. See [docs/guest-svc-abi.md](docs/guest-svc-abi.md).
- HIPC/CMIF guest IPC slice: bounded service registration and process-owned session handles are now reachable from guest A64 through private Lucid SVCs. Guest code can open a registered service by name, submit a raw-data-only HIPC/CMIF request from its own memory, receive the encoded SFCO response back into guest memory, and close its session. The current parser intentionally rejects PID/handle sections, descriptors, domain objects, and unsupported transport forms; this is not Horizon IPC compatibility. See [docs/ipc-service-sessions.md](docs/ipc-service-sessions.md) and [docs/guest-svc-abi.md](docs/guest-svc-abi.md).

The process runtime's connected guest SVC set is documented in [docs/guest-svc-abi.md](docs/guest-svc-abi.md). The CLI `--kernel-svc-demo`, `--guest-ipc-demo`, `--nso-loader-demo`, `--nro-process-demo`, `--guest-thread-demo`, and `--guest-process-demo` (launcher menu options 7-12) exercise guest instructions through the process runtime. The demos cover HIPC/CMIF calls, NSO LZ4 loading, process-owned NRO loading, guest thread creation and scheduler handoff, and child-process creation from an in-memory static ELF.

The LXP format is an original synthetic test container. It is not a Nintendo executable format and does not implement a guest operating system, syscalls, dynamic linking, or console services. See [docs/homebrew-format.md](docs/homebrew-format.md).

LucidSwitch2 accepts `.nsp` packages for read-only PFS0 directory inspection through `--inspect-nsp`. The library UI also accepts `.nsp` files, validates the PFS0 file table and data ranges locally, and summarizes package entries. Phase 9 adds a restricted original-Switch NRO execution prototype for plaintext images with a direct branch entry and a bounded MOD0 relocation subset (relative RELA/RELR entries only). It uses the incomplete A64 interpreter; the process scheduler and HIPC/CMIF service-session router are host-side foundations only, not connected to Horizon syscalls, guest TLS command buffers, or named services. The guest console GPU is not implemented, so ordinary homebrew applications and commercial games are not expected to run. It does not process NCA containers or protected content. Switch 2 now has an eight-context A64 CPU cluster with deterministic round-robin and parallel host-worker execution over synchronized shared memory, but still has no Switch 2 executable loader or Horizon game runtime. See [docs/switch-architecture.md](docs/switch-architecture.md), [docs/switch-executable-inspection.md](docs/switch-executable-inspection.md), [docs/restricted-nro-homebrew-runner.md](docs/restricted-nro-homebrew-runner.md), and [docs/nsp-package-import.md](docs/nsp-package-import.md), and [docs/svc-dispatch.md](docs/svc-dispatch.md). Research-source notes, including the supplied ROMSLAB link, are in [docs/research-sources.md](docs/research-sources.md).

The Switch 2 CPU-cluster demo runs eight independent A64 contexts against shared guest memory using deterministic round-robin scheduling. The shared bus synchronizes concurrent host-thread accesses and its 16-byte-granule exclusive-reservation versions. This supplies coherent shared backing memory, not private CPU cache emulation, a complete ARM memory model, full cache coherency, Horizon scheduling, or game compatibility.

The graphics path is a clean-room renderer foundation, not Switch 2 GPU emulation. When Vulkan and glslc are available, the native backend executes the project's own vertex and fragment shaders, consumes Vulkan vertex/index buffers, samples device-local texture images, performs depth-tested rendering, and reads back the completed off-screen image. With SDL2, it can present by blitting the GPU target into a real Vulkan swapchain. The CPU reference renderer remains the portable fallback. The Vulkan path currently uses synchronous queue waits and a single fixed shader pair; it does not translate console shaders or implement console GPU commands. See [docs/gpu-foundation.md](docs/gpu-foundation.md).

The exception path is deliberately limited: it models selected SVC and IRQ entry to EL1 plus ERET. Only two EL0 SVCs are dispatched by the host; the timer value is a deterministic virtual counter, not the physical Switch counter frequency.

The interpreter and MMU are educational foundations, not a complete ARMv8-A implementation. The walker supports only one documented 4 KiB / 48-bit TTBR0 regime and does not implement the full architectural permission, fault, cacheability, ASID, or TLB maintenance model. See [docs/a64-subset.md](docs/a64-subset.md), [docs/mmu-stage1.md](docs/mmu-stage1.md), and [docs/known-limitations.md](docs/known-limitations.md).

## Build

Requirements:
- CMake 3.20 or newer
- A C++20 compiler (Visual Studio 2022 17.4+, Clang 15+, or GCC 12+)
- Optional: Vulkan SDK plus glslc for the native GPU pipeline, and SDL2 development files for Vulkan swapchain presentation; the software renderer and LXP loader work without these tools

### Download the latest Windows EXE

The GitHub Actions workflow builds and tests the Windows x64 executable on every
push to any branch, every pull request targeting any branch, and manual workflow
runs. After the Windows job succeeds, it uploads an artifact named
`LucidSwitch2-Windows-x64` (kept for 30 days).

To download it:
1. Open the [LucidSwitch2 Actions page](https://github.com/LRV2017/LucidSwitch2/actions).
2. Open the newest successful **CI** run.
3. Scroll to **Artifacts** and download **LucidSwitch2-Windows-x64**.
4. Extract the downloaded ZIP. It contains `lucidswitch2.exe`, this README,
   the license, and a short build-information file.

Double-click `lucidswitch2.exe` to open its interactive launcher menu. The
menu stays open and lets you run the emulator self-check, the eight-core CPU
demo, the graphics renderer demo, GPU detection, compatibility reports, and a
built-in homebrew test program. You can also open PowerShell in the extracted
folder and run `& ".\\lucidswitch2.exe" --self-test`.

This is still a console-based research build, not a native graphical emulator
frontend or a playable Switch / Switch 2 emulator. It does not launch retail
games. The menu gives you visible, repeatable ways to verify the systems that
are actually implemented.

### Run the downloaded EXE

1. Extract the artifact ZIP completely.
2. Double-click `lucidswitch2.exe`.
3. Choose `1` to run the self-check. You should see several `[PASS]` lines.
4. Press Enter to return to the menu. Choose `0` when finished.

If you launch it from PowerShell instead, run
`.\lucidswitch2.exe --menu` to open the same menu, or use
`.\lucidswitch2.exe --help` to list command-line options.

### Windows (PowerShell)

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release
    ctest --test-dir build -C Release --output-on-failure
    .\build\Release\lucidswitch2.exe --self-test
    .\build\Release\lucidswitch2.exe --run
    .\build\Release\lucidswitch2.exe --gpu-info
    .\build\Release\lucidswitch2.exe --switch2-cpu-demo
    .\build\Release\lucidswitch2.exe --graphics-demo
    .\build\Release\lucidswitch2.exe --graphics-demo --window
    .\build\Release\lucidswitch2.exe --graphics-demo --vulkan
    .\build\Release\lucidswitch2.exe --graphics-demo --window --vulkan
    .\build\Release\lucidswitch2.exe --create-homebrew-sample .\build\register_demo.lxp
    .\build\Release\lucidswitch2.exe --compat-report all
    .\build\Release\lucidswitch2.exe --inspect-nsp .\your-game.nsp
    .\build\Release\lucidswitch2.exe --inspect-switch-executable .\homebrew.nro
    .\build\Release\lucidswitch2.exe --run-nro .\minimal-homebrew.nro 1000
    .\build\Release\lucidswitch2.exe --inspect-homebrew .\build\register_demo.lxp
    .\build\Release\lucidswitch2.exe --run-homebrew .\build\register_demo.lxp 3

### Linux / macOS

    cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --parallel
    ctest --test-dir build --output-on-failure
    ./build/lucidswitch2 --self-test
    ./build/lucidswitch2 --run
    ./build/lucidswitch2 --gpu-info
    ./build/lucidswitch2 --switch2-cpu-demo
    ./build/lucidswitch2 --graphics-demo
    ./build/lucidswitch2 --graphics-demo --window
    ./build/lucidswitch2 --graphics-demo --vulkan
    ./build/lucidswitch2 --graphics-demo --window --vulkan
    ./build/lucidswitch2 --create-homebrew-sample ./build/register_demo.lxp
    ./build/lucidswitch2 --compat-report all
    ./build/lucidswitch2 --inspect-nsp ./your-game.nsp
    ./build/lucidswitch2 --inspect-switch-executable ./homebrew.nro
    ./build/lucidswitch2 --run-nro ./minimal-homebrew.nro 1000
    ./build/lucidswitch2 --inspect-homebrew ./build/register_demo.lxp
    ./build/lucidswitch2 --run-homebrew ./build/register_demo.lxp 3

The included register demo sets X0 to 42, sets X1 to 0xC0DE, and then branches to itself. With a budget of three instructions the host pauses execution and prints the register state. The default homebrew run budget is 100,000 instructions; the maximum accepted CLI budget is 10,000,000.

## Frontend prototype

Open frontend/index.html in a modern browser to preview the console-inspired home screen, game library, settings, local metadata-only import flow, and basic controller detection. This is not yet a native desktop application and cannot launch imported files.

## Roadmap

Phases 1-8 established the host and research foundation. Phase 9 adds a restricted NRO execution experiment. Subsequent work expands CPU coverage, adds process/thread and raw IPC foundations, and supports a small MOD0 relocation subset. General original-Switch homebrew and Switch 2 software still require substantial target-specific engineering.

1. Host foundation: build system, memory primitives, CPU execution loop, lifecycle, diagnostics, and CI.
2. CPU research: validate A64 instruction groups using public specifications and differential test vectors.
3. Architecture research: document hardware requirements and define testable interfaces.
4. System foundation: selected exceptions, system registers, memory translation, timers, interrupts, and device abstractions.
5. Graphics foundation: indexed geometry, depth framebuffer, textures, guest test commands, and desktop preview.
6. Homebrew test environment: original LXP format, bounded loading/execution, sample programs, and malformed-package tests.
7. Native graphics execution: native Vulkan shader pipeline, GPU-side geometry/textures, off-screen readback, and optional SDL2 swapchain presentation.
8. Compatibility research baseline: separate original-Switch and Switch 2 target profiles, plaintext NRO0/NSO0 metadata inspection, architecture documentation, and explicit compatibility-gap reports.
9. Homebrew image loading: restricted NRO execution for plaintext, uncompressed images with a direct branch entry and relative-only MOD0 relocations. Symbol linking, imports, full segment permissions, and the standard homebrew runtime remain future work.
10. CPU completion work: expand scalar FP precision/control, implement advanced SIMD/NEON, atomics/exclusives, broader exception handling, and target-specific CPU extensions.
11. Kernel/process model: address-space management, SVC ABI, process/thread state, scheduler, handles, TLS, synchronization, and timers.
12. Horizon IPC and services: guest HIPC descriptors/handles, CMIF domains, SVC IPC integration, a guest-facing service manager, and selected documented homebrew-facing services.
13. Platform services: filesystem, content access, input, audio, display, and application lifecycle.
14. Original Switch graphics emulation: research and implement a separate guest GPU command processor, shader translation, memory layouts, and synchronization path.
15. Switch 2 architecture and graphics: implement and validate Switch 2-specific CPU, memory, OS, and GPU behavior independently from the original Switch.
16. Compatibility laboratory: reproducible test corpus, homebrew test suites, per-title diagnostics, and performance profiling.

Later phases remain conditional on test evidence. No phase guarantees that every commercial title can be made compatible. Protected retail-content decryption and production/title-key handling are not part of this implementation.

Phase 8 does not make the project a console emulator. It establishes separate hardware profiles, an original-Switch executable metadata inspector, and a testable map of what still must be implemented for either target.

## Contributing

Please open an issue before a large change. Include the subsystem, public specification or original test, build/test commands, and known limitations. Do not submit firmware, keys, game dumps, leaked SDKs, or proprietary source/assets.

## Legal and naming

LucidSwitch2 is an independent research project and is not affiliated with, endorsed by, or sponsored by Nintendo. Nintendo Switch and related marks belong to their respective owner. This repository does not distribute Nintendo software, firmware, keys, or games. Users are responsible for complying with applicable laws and the terms governing any files they provide.

## License

The source code is licensed under the MIT License. See LICENSE.
