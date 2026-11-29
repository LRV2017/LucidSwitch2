# Bounded plaintext NSO loader

The NSO inspector and loader are separate components. The inspector validates
the plaintext NSO0 header and reports segment layout. The loader goes further:
it decodes selected NSO segments and maps the resulting image into a checked
guest address space.

## Implemented profile

- Accepts NSO0 only, within the inspector's 256 MiB input bound.
- Validates the 0x100-byte header, version, reserved word, known flags, file
  ranges, guest memory ranges, and segment overlap before loading.
- Loads text, read-only data, and data segments.
- Decodes flagged LZ4 block-compressed segments using a bounded decoder with
  checked literal runs, match offsets, match lengths, and exact output sizes.
- Verifies SHA-256 for each segment whose NSO hash-check flag is set.
- Maps text as read/execute, or execute-only when requested by the NSO flag;
  maps rodata read-only; maps data read/write.
- Reserves zero-initialized BSS after the data segment and returns a caller-
  supplied, validated entry offset within text.
- Tracks mapped regions and supports unload/rollback.
- kernel::Runtime::load_process_nso adds a caller-reserved stack, accounts
  for image and stack memory against the per-process budget, and places the
  image in the process-owned address space used by scheduled guest threads.

The NSO header's LZ4/hash/execute-only flag fields and three segment hash slots
are described in the public NSO0 format documentation. This implementation
uses the flags that are present in the input; it does not infer that a file is
complete or compatible just because its header is valid.

## Explicitly unsupported

- ZBIC/Zstandard-compressed NSO sections are rejected.
- No MOD0/dynamic relocation processing is performed for NSO.
- No symbol resolution, PLT/GOT binding, imported module loading, or dynamic
  linker is present.
- The caller supplies the entry offset. No Horizon loader-config metadata,
  process creation parameters, TLS setup, argument block, or process resource
  initialization is generated.
- No Horizon SVC ABI or Horizon service manager is provided by this loader.
- An original-Switch NSO module is not a Switch 2 executable/container path.
- Retail NCA content, protected-content decryption, production/title keys, and
  commercial title launch are not implemented.

## Runnable demonstration

Run:

    lucidswitch2 --nso-loader-demo

The launcher menu exposes the same demonstration as option 9. It builds a
small synthetic NSO in memory with an LZ4-compressed A64 text segment, a
flagged SHA-256 digest, rodata, data and BSS; loads it into a process; schedules
a guest thread at the supplied entry point; and executes two instructions.
The expected result is X0 = 42. This is an original test module and does not
represent a commercial homebrew title or a Horizon-compatible launch.

The lucid_nso_loader_tests target exercises segment data, W^X
permissions, BSS initialization, SHA-256 failure, malformed LZ4 failure,
ZBIC rejection, unload, and execution through kernel::Runtime.
