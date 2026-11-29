# Known Limitations

This document is intentionally blunt so the project's maturity is not overstated.

- The A64 interpreter implements only the documented subset in a64-subset.md, not the complete ARMv8-A instruction set. Scalar S/D FP support is limited to FMOV, FADD, FSUB, FMUL, and FDIV; Advanced SIMD is a small integer-only subset; exclusive memory support is limited to aligned 32/64-bit LDXR/LDAXR/STXR/STLXR and CLREX.
- The stage-1 MMU supports only one constrained 4 KiB / 48-bit TTBR0 regime with EL1 permission interpretation; it is not a complete ARMv8-A translation implementation.
- No TTBR1, ASIDs, additional translation granules, stage-2 translation, complete TLB maintenance instructions, memory attribute handling, or full architectural fault syndromes are implemented.
- MRS/MSR writes to TTBR0_EL1 and TCR_EL1 update the modeled register bank but do not yet reconfigure the active Stage1Mmu.
- Exception routing models selected EL1 state and vector slots only; there is no full exception entry/return, banked state, or privilege-transition model.
- Timer output, interrupt-controller signals, and MMIO device accesses are not yet connected to CPU execution.
- The guest GPU command processor accepts only the original documented Lucid test packet format; it is not a console GPU command processor.
- Lucid now has a private cooperative process/thread runtime, per-process checked address spaces, a small guest SVC ABI, and a raw-data-only guest HIPC/CMIF path into host-registered services. These are research/test facilities, not a Horizon-compatible kernel, process manager, service manager, or system-service implementation.
- Only a restricted minimal NRO0 homebrew execution prototype exists; it is not a general console executable/package loader.
- No firmware, keys, game images, SDK files, leaked materials, or commercial assets are included or supported by this scaffold.
- The memory bus is a generic host-side physical backing store, not a map of any real console.
- The emulator can run original LXP test programs and a narrow synthetic/minimal NRO profile. It is not a commercial game loader.
- A successful build, self-test, or CPU demo is not proof that console software can boot or run.
- No Nintendo Switch 2 hardware compatibility or commercial game compatibility is claimed.
- A separate Switch 2 CPU-cluster experiment has eight independent A64 contexts and deterministic round-robin stepping over shared guest memory. It is not integrated into the single-core `Emulator`, does not use real host parallelism, and does not model cache coherency, barriers, affinity, or Horizon scheduling. The guest memory bus now models conservative exclusive reservations for interleaved core execution, but is not safe for simultaneous host-thread access.

## Graphics foundation and Phase 5

The guest GPU memory class is bounded host-backed storage, not a hardware memory controller. The original command processor supports begin-frame, clear, filled rectangle, present, create/destroy texture, indexed draws, and depth clear. The CPU reference backend implements deterministic triangle rasterization, depth testing, and texture sampling. See gpu-foundation.md.

## Phase 7 native Vulkan graphics

- The native backend requires Vulkan development files and glslc at configure/build time. Other builds use the software reference backend.
- Only the project's original vertex/fragment shader pair is supported. There is no guest shader translator, arbitrary pipeline state, or console graphics API implementation.
- Vertex and index data are uploaded into host-visible coherent Vulkan buffers. Texture and render-target images are device-local.
- The native frame path uses synchronous queue-idle waits. It does not yet implement frames in flight, asynchronous upload rings, or a fence-driven render scheduler.
- SDL2 presentation requires a desktop Vulkan surface. The implementation renders to an off-screen color/depth target and blits into a swapchain image; a surface must support transfer-destination use and the selected blit format.
- No MSAA, alpha blending, stencil, mipmaps, compressed/tiled guest textures, render-target sampling, compute, multi-pass effects, or shader caching are implemented.
- A software Vulkan device such as Mesa lavapipe executes the Vulkan pipeline but does not provide hardware GPU acceleration. The backend reports device class separately from native shader-pipeline availability.

## Phase 6 homebrew environment

- LXP is an original synthetic test package, not a Nintendo, NSO, NSP, XCI, ELF, or other commercial console executable format.
- Only a 48-byte LXP v1 header, raw code/data payload, bounded zero-filled BSS, and a reserved stack are supported.
- No relocations, dynamic linking, imported functions, syscalls, filesystem access, threads, GPU APIs, guest OS, or system services are implemented.
- The runner executes only the documented A64 subset and pauses at a host instruction budget; it does not provide a program exit syscall or commercial-game compatibility.
- CRC-32 detects accidental payload corruption but does not authenticate a package or prove its origin.


## Phase 8 compatibility research

- The NRO0/NSO0 inspector reads plaintext metadata. The restricted standalone NRO runner and new process-owned NRO loader accept plaintext NRO0 with a direct entry branch and bounded relative MOD0 relocation support; neither decompresses NRO variants, performs symbol linking, imports modules, or provides Horizon services.
- NRO inspection and the restricted NRO runner currently support the classic uncompressed file-offset layout; compressed/extended NRO variants are rejected.
- A separate bounded NSO loader now decodes flagged LZ4 blocks, verifies flagged SHA-256 segment digests, maps text/rodata/data with execute/read/write permissions, reserves BSS, and can load the image into the private process runtime. It rejects ZBIC/Zstandard-compressed sections and does not perform NSO dynamic relocations, symbol resolution, imports, TLS setup, or Horizon launch configuration. See nso-loader.md.
- No NCA content archive parser or encrypted content processing is implemented.
- No production keys or title keys are stored, retrieved, derived, or used.
- Original Switch and Switch 2 have distinct compatibility profiles. Parsing an original-Switch NRO0 or NSO0 header is not Switch 2 support.
- There is no Horizon-compatible process runtime, full Horizon SVC ABI, preemptive Horizon scheduler, HIPC descriptor/domain transport, named Horizon service set, filesystem service, audio/input/display service set, or target GPU command processor.
- The Vulkan renderer is a host renderer for original LucidSwitch2 test geometry. It does not emulate Maxwell or Ampere guest GPU commands or shaders.
- No commercial Switch or Switch 2 game is currently loadable or claimed compatible.


## Phase 9 restricted NRO runner

- The restricted Phase 9 NRO runner accepts only plaintext, uncompressed NRO0 with a zero flags field. NSO modules use the separate profile in nso-loader.md.
- The NRO-start branch must be an A64 B-immediate instruction that targets the validated .text segment.
- MOD0 parsing supports only bounded, symbol-free AArch64 RELATIVE/NONE RELA entries and RELR relative relocations; other relocation types are rejected.
- The new process-runtime loader accepts a caller-supplied image base and maps text RX, rodata R, data RW and BSS RW, copying relocation-prepared BSS bytes into the process address space. It uses a caller-reserved stack and the process memory budget. See [nro-process-loader.md](nro-process-loader.md).
- The legacy standalone `--run-nro` runner still uses a fixed 64 KiB stack, bounded guest memory, and a maximum 10,000,000-instruction budget with one coarse RWX mapping.
- The emulated CPU supports only the documented A64 subset. Real homebrew commonly depends on many instructions and services not implemented here.
- No Horizon loader-configuration entries or Horizon-compatible syscall ABI are provided. The private Lucid guest process runtime exposes selected SVCs for process/thread identity, synchronization objects and waits, checked process-memory management, and raw-data-only HIPC/CMIF service calls. Horizon named services, filesystem/content access, input, audio, display, and guest GPU command processing are not integrated.
- An instruction-budget stop proves only that this small program ran for the requested number of instructions; it is not evidence of game compatibility.
- Protected NSP/XCI/NCA content and production/title-key decryption are not supported.


## NSP package import

- NSP import validates only the PFS0 directory metadata and the filenames/ranges of its entries.
- NCA, ticket, and certificate payloads are not read or extracted. The parser classifies them by filename and size only.
- NCA headers and protected sections are not decrypted or parsed; production/title keys are not imported or used.
- Every imported package remains marked not launchable. The runtime and guest systems required by a Switch title are not implemented.
- The frontend accepts `.nsp` files and persists a local summary only; it does not retain/upload package bytes.


## Phase 10 initial scalar floating-point support

- The CPU context models 32 128-bit SIMD/FP registers. It supports selected scalar S/D transfers/arithmetic and a small integer-vector subset (ADD/SUB and AND/ORR/EOR); this is not complete NEON.
- FMOV is bit-preserving for the supported general-register and scalar FP lane transfers; full SIMD lane semantics are not modeled.
- Scalar arithmetic uses host `float`/`double` operations. FPCR/FPSR, architectural rounding modes, exception flags and traps, flush-to-zero controls, and implementation-specific NaN behavior are not modeled.
- Advanced SIMD remains mostly unsupported: vector loads/stores, lane insert/extract, comparisons, shifts, permutations, saturation/halving, vector floating-point, table lookups, and crypto are not implemented.
- The limited scalar FP support does not materially establish commercial title compatibility; the CPU core still lacks many common A64 integer instructions, atomics/exclusives, and target-specific architectural behavior.


## Phase 11 AArch64 scalar integer expansion

- The interpreter adds MOVN, ADR/ADRP, logical immediates, CSEL/CSINC/CSINV/CSNEG, UDIV/SDIV, LSLV/LSRV/ASRV/RORV, MADD/MSUB, BL and BLR. This is still a small subset of ARMv8-A.
- Most Advanced SIMD/NEON vector instructions, atomic/exclusive memory operations, pointer authentication, broad load/store addressing modes, exception-syndrome completeness, and full system-register behavior remain unimplemented.
- These additional instructions are CPU groundwork; the bounded NSO loader and restricted NRO runner do not provide a general Horizon loader, Horizon ABI, full service manager, guest GPU, or commercial-game launch path.


## Guest kernel runtime substrate

- The private process/thread scheduler is deterministic and cooperative. It is not preemptive, has no timer quantum, and is not a Horizon scheduler.
- Event, semaphore, and mutex operations are exposed through Lucid-private guest SVCs: event create/signal/clear/wait, semaphore create/release/wait, and mutex create/lock/unlock. Waits block the cooperative guest thread on a process-owned wait key and retry the SVC after wake-up. Guest memory map/unmap/protect SVCs operate on the calling process's address space and reject writable-executable permissions. A guest can create another thread in its own process with a validated entry, stack, argument and priority, and can create a child process from a bounded static AArch64 ELF image already in its own readable memory. The child receives a separate address space, mapped ELF, stack and initial thread. These are private test conventions, not Horizon ABI behavior; filesystem/path-based launch, dynamic executable linking, wait-all, timeouts, priority inheritance, robust owner-death behavior, cross-process thread creation, transfer memory, and the Horizon handle ABI remain unsupported.
- The process runtime owns checked address spaces and can load restricted AArch64 static ELF and the bounded NSO profile. General Horizon loader metadata, launch arguments, TLS ABI, dynamic linking, and Horizon services remain unimplemented.


## HIPC/CMIF framing foundation

- The parser supports only raw-data-only HIPC frames and CMIF Request/RequestWithContext messages. Pointer/static descriptors, send/receive/exchange buffers, PID, special headers, copied/moved handles, and CMIF domain objects are rejected.
- The service registry has bounded registration/session lifecycle (64 services / 4,096 sessions), owner checks, and bounded dispatch. Guest SVCs can open a registered service, submit a raw HIPC/CMIF message from process memory, copy its SFCO response back into process memory, and close the session. This is Lucid-private IPC plumbing, not Horizon service-manager emulation.
- No guest HIPC descriptor/handle transport, TLS command buffers, TIPC, cross-process handle transfer, named Horizon service implementation, or full HIPC ABI exists.


## NRO MOD0 relocation subset

- The loader validates a MOD0 header, BSS start/end offsets, and a bounded DT_* table.
- RELA supports only R_AARCH64_NONE and symbol-free R_AARCH64_RELATIVE. RELR supports bounded relative pointer adjustments.
- Symbol-based relocations, PLT/GOT symbol resolution, imported modules, versioning, exception metadata, RELRO permission transitions, and LNY extension behavior are not implemented.


## AArch64 integer pair memory operations

- Integer LDP/STP supports W/X pairs with signed-offset, pre-index, and post-index addressing. SIMD/FP pair loads/stores and non-temporal pair forms remain unsupported.
- Pair accesses use one bounded memory operation; faulting loads leave destination registers and writeback state unchanged. The wider load/store instruction family is still incomplete.


## AArch64 scalar load/store addressing

- Scalar unscaled, pre-index and post-index integer forms are supported for selected byte/halfword/word/doubleword transfers, including sign-extending loads.
- Register-offset addressing, SIMD/FP vector memory operations, unprivileged access, exclusive/atomic operations, and other addressing forms remain unsupported.


## AArch64 register-offset memory operations

- Integer register-offset LDR/STR supports UXTW, LSL, SXTW and SXTX index extensions and optional element-size scaling.
- SIMD/FP vector memory operations and exclusive/atomic accesses remain unsupported; no multi-core memory ordering model is present.


## Initial EL0 SVC dispatch

- SVC 0x10 returns virtual processor 0 because the current execution model has one CPU.
- SVC 0x1E returns the deterministic virtual timer counter. The counter currently advances one tick per guest instruction and is not calibrated to the Switch hardware counter frequency.
- The private Lucid SVC ABI additionally includes guest ExitThread, GetProcessId, GetThreadId, YieldThread, CreateThread, CreateProcess from a bounded in-memory static ELF, ConnectToService, SendSyncRequest, CloseSession, event/semaphore/mutex operations, synchronization-handle closure, and checked memory map/protect/unmap calls. These immediate values are not Horizon syscall definitions. Horizon-compatible WaitSynchronization, process launch configuration, timeouts, priority inheritance, transfer memory, descriptor/domain IPC, named services, memory query ABI, and the rest of the Horizon SVC table are not implemented.


## AArch64 literal loads

- PC-relative LDR W, LDR X, and LDRSW literal loads are supported. PRFM literal is treated as a no-op hint.
- SIMD/FP literal loads and full prefetch/cache-hint behavior remain unsupported.


## AArch64 carry arithmetic

- ADC/ADCS and SBC/SBCS are implemented for W/X registers with carry-in and borrow-in semantics and NZCV updates on flag-setting forms.
- This does not make the integer core complete; several extended arithmetic, bitfield, atomic, system, and SIMD instruction groups remain missing.


## AArch64 memory-barrier instruction subset

- DMB and DSB encodings with non-reserved option fields, plus ISB SY, are recognized.
- These instructions retire as sequencing points because the current interpreter executes one guest instruction at a time, memory writes complete synchronously, and instruction fetch is performed afresh for each step.
- This does not implement host-thread fences, a weakly ordered guest memory model, cache maintenance, instruction-cache synchronization, or true SMP ordering. A concurrent CPU/JIT backend must replace this simplified behavior with an explicit architectural memory model.


## SIMD/FP register-pair memory operations

- LDP/STP supports selected S, D, and Q SIMD/FP register pairs with signed-offset, pre-index, and post-index addressing.
- Single-element vector loads/stores, LD1/ST1 structure operations, lane loads/stores, replicate loads, and SIMD/FP register-offset addressing remain unsupported.


## SIMD/FP single-register unsigned-offset loads and stores

- Unsigned-immediate STR/LDR supports S (32-bit), D (64-bit), and Q (128-bit) SIMD/FP register transfers.
- Unscaled, pre-index, post-index, register-offset, structure, lane, and replicate vector memory operations remain unsupported.


## AArch64 acquire/release scalar memory operations

- LDAR and STLR support aligned 32-bit and 64-bit general-register transfers.
- Acquire/release sequencing is represented by synchronous instruction ordering only. There are no host-thread fences or weak-memory visibility rules until a true concurrent guest CPU scheduler is introduced.


## Parallel CPU execution and shared memory

- The Switch 2 CPU-cluster experiment now offers a parallel host-worker mode with one worker per core and a bounded per-core instruction budget.
- The shared MemoryBus synchronizes mappings, reads, writes, and exclusive reservations; normal stores update reservation versions under the same lock as the byte write.
- This is coherent shared backing memory, not a model of private CPU caches or the complete AArch64 weak-memory model. DMB/DSB/ISB and acquire/release instructions remain sequential approximations.
- Native JIT, code-cache invalidation, cache-maintenance behavior, TLB shootdowns and hardware-faithful SMP remain unimplemented.


## AArch64 basic-block cache

- `A64BlockCache` caches short basic blocks of instruction words for direct/identity-mapped guest memory and reuses them through the existing interpreter.
- Memory mappings carry generation identifiers. Guest writes and permission changes advance a region generation; cached blocks from stale generations are discarded before reuse. Self-modifying code is detected at instruction boundaries.
- The current cache is not a native JIT: it does not emit host machine code, perform register allocation, specialize instructions, or support translated virtual-address cache tagging. It is an optimization and invalidation foundation for a later recompiler.


## Standalone Switch 2 ELF test runner

- `--run-switch2-elf` loads only bounded static ELF64 little-endian AArch64 `ET_EXEC` homebrew segments and runs them with the cached A64 interpreter and a generic test stack.
- It does not create Horizon process metadata, TLS, IPC command buffers, application launch arguments, system-service sessions, or a guest GPU context. The CPU starts from the supplied ELF entry point and is instruction-budgeted.
- The command is a loader/execution test harness. A program reaching its instruction budget is not evidence that it is a Switch 2 game or Horizon application.


## Kernel synchronization object limitations

- Runtime supports host-side manual/auto-reset events, counting semaphores and recursive mutex ownership through process-owned handles. Wait probes are nonblocking and use the cooperative wait-key scheduler; they are not a drop-in Horizon WaitSynchronization/ArbitrateLock ABI.
- Priority inheritance, robust mutex owner death semantics, timeout clocks, wait-all, cancellation races and cross-process handle transfer are not implemented.


## Atomic instruction limitations

A64 LSE LDADD/LDCLR/LDEOR/LDSET/LDSMAX/LDSMIN/LDUMAX/LDUMIN/SWP operations are implemented on a synchronized shared backing store for 8/16/32/64-bit operands. The acquire/release variants use that same serialized host model; there are no per-core store buffers, private cache hierarchies, weak-memory reordering, realistic cache maintenance or pair-exclusive load/store instructions. The memory bus uses a conservative 16-byte exclusive reservation version granule; this is not a claim about physical console monitor granularity.


## Compare-and-swap limitations

The AArch64 LSE CAS/CASA/CASL/CASAL instructions are implemented for 8/16/32/64-bit operands through the synchronized MemoryBus compare-exchange primitive. CASP/CASPA/CASPL/CASPAL support atomically comparing and replacing a pair of 32-bit words or 64-bit doublewords. Acquire/release encodings use the serialized shared-memory model and do not provide a full Arm weak-memory or private-cache model.
