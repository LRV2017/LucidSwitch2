# Process-owned restricted NRO loader

The restricted NRO0 loader is now available as both a legacy standalone
runner and a process-runtime loader. The process-runtime path maps the module
into the guest process's own checked address space and executes its entry
through the same scheduler and A64 block cache used by the ELF and NSO
process paths.

## Implemented profile

- Accepts bounded plaintext NRO0 with a zero flags field.
- Requires the minimal entry stub to be an AArch64 direct B instruction
  targeting the validated .text segment.
- Applies the existing bounded, symbol-free MOD0 relocation subset:
  AArch64 RELATIVE/NONE RELA records and RELR relative relocations.
- Computes relocations against the caller-supplied guest image base rather
  than assuming the standalone runner's fixed base.
- Maps .text as read/execute, .rodata as read-only, .data as read/write, and
  BSS as read/write in separate checked memory regions.
- Copies relocation-prepared BSS bytes after zero-initialized mapping, so
  relative pointers written into BSS survive into the guest process.
- Accounts mapped segments, BSS and the caller-reserved stack against the
  process's 512 MiB memory budget.
- Returns the entry point and 16-byte-aligned stack pointer for the caller
  to use when creating the process's first guest thread.
- Supports unloading the direct memory-loader mapping. Process termination
  releases all process-owned mappings.

## Explicit limits

- This is not a Horizon process loader or Nintendo ABI implementation.
- The NRO file must be plaintext and uncompressed; the NRO flags field must
  be zero.
- Only the direct B entry stub is accepted; BL entry stubs are rejected.
- Only bounded relative RELA/RELR relocations are accepted. Imports, symbol
  resolution, PLT/GOT linking, imported module dependencies, and general
  dynamic linking are not implemented.
- No Horizon loader configuration entries, TLS setup, process resource
  initialization, argument/environment block, filesystem service, or named
  Horizon service support is generated.
- The legacy standalone --run-nro path still uses a coarse RWX mapping and
  the standalone runner's fixed stack. Use --nro-process-demo to exercise
  the newer process-owned W^X path.
- This is an original-Switch NRO profile, not a Switch 2 executable loader.
- The loader does not decrypt or process protected NCA content and does not
  make commercial titles loadable.

## Runnable demonstration

Run:

    lucidswitch2 --nro-process-demo

The launcher exposes the same demo as menu option 10. It constructs a small
synthetic NRO, loads it into a process-owned address space, creates and
schedules a guest thread at the validated entry, and executes two A64
instructions. The expected register result is X0 = 42.

The lucid_nro_loader_tests target also covers MOD0 RELA and RELR behavior
and checks that guest code reads a relocated pointer copied into mapped BSS.
