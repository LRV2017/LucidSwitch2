# Lucid guest SVC test ABI

This document specifies the small system-call interface connected to the
scheduled guest-process execution path.

**This is Lucid's private test ABI. It is not Horizon OS, Nintendo Switch, or
Switch 2 syscall compatibility.** These SVC immediate values and calling
conventions are implementation-specific and must not be described as real
Horizon syscall definitions.

## Calling convention

A guest running at EL0 executes an AArch64 `SVC #imm16` instruction. The CPU
exception path records the immediate in `ESR_EL1`, the next guest PC in
`ELR_EL1`, and the caller's PSTATE in `SPSR_EL1`. The process runtime checks
that the exception is an EL0 SVC before dispatching a supported call.

For a returning call, results are placed in the documented registers and the
saved exception state is restored before the same guest thread resumes at EL0.
Calls that change scheduling or terminate the thread update the real scheduler.
Unknown SVCs are not silently accepted: they remain at the guest's configured
EL1 exception vector.

All guest pointer arguments are virtual addresses in the calling process's
own checked address space. Memory reads and writes are validated by that
process's `MemoryBus`; service code is not handed raw host pointers.

## Implemented calls

| Immediate | Name | Inputs | Result / behavior |
|---:|---|---|---|
| `0x01` | `ExitThread` | `X0` currently ignored | Terminates the calling thread and dispatches the next ready thread, if one exists. |
| `0x02` | `GetProcessId` | None | Returns the calling process ID in `X0`. |
| `0x03` | `GetThreadId` | None | Returns the calling thread ID in `X0`. |
| `0x04` | `YieldThread` | None | Returns from the exception and yields to the priority/FIFO scheduler. |
| `0x10` | `GetCurrentProcessorNumber` | None | Returns virtual processor 0 in `X0`; this process runtime currently schedules one CPU context at a time. |
| `0x1E` | `GetSystemTick` | None | Returns the runtime's deterministic tick count in `X0`. One tick is added per retired guest instruction executed by this runtime instance. |
| `0x40` | `SendSyncRequest` | `X0` session handle, `X1` guest request pointer, `X2` request size, `X3` guest response pointer, `X4` response capacity | Sends one raw-data-only HIPC/CMIF request through the owned session. `X0` returns status (0 success, 1 session/dispatch error, 2 invalid guest memory/arguments, 3 response buffer too small); `X1` returns response bytes written. |
| `0x41` | `CloseSession` | `X0` session handle | Closes the process-owned service session and kernel handle. `X0` returns 0 on success, 1 on failure. |
| `0x42` | `ConnectToService` | `X0` guest pointer to service name, `X1` byte length (1-8) | Opens a registered service for the calling process. `X0` returns the new process-owned session handle (or 0); `X1` returns 0 on success and 1 on failure. |
| `0x50` | `CreateEvent` | `X0` initially-signaled flag, `X1` auto-reset flag | Creates an event. `X0` returns the process-owned handle (or 0); `X1` returns status (0 success, 1 failure). |
| `0x51` | `SignalEvent` | `X0` event handle | Signals and wakes matching guest waiters. `X0` returns 0 on success, 1 on failure. |
| `0x52` | `ClearEvent` | `X0` event handle | Clears the event signal. `X0` returns 0 on success, 1 on failure. |
| `0x53` | `WaitEvent` | `X0` event handle | Returns 0 when signaled, 1 for an invalid handle. When unsignaled, the calling guest thread blocks on the event and retries this SVC when awakened. |
| `0x54` | `CreateSemaphore` | `X0` initial count, `X1` maximum count | Creates a semaphore. `X0` returns the handle (or 0); `X1` returns status. |
| `0x55` | `ReleaseSemaphore` | `X0` semaphore handle, `X1` release count | Adds permits. `X0` returns the previous count; `X1` returns status (0 success, 1 failure). |
| `0x56` | `WaitSemaphore` | `X0` semaphore handle | Consumes a permit and returns 0; if no permit is available, the calling thread blocks and retries after wake-up. Invalid handles return 1. |
| `0x57` | `CreateMutex` | `X0` recursive flag | Creates a mutex. `X0` returns the handle (or 0); `X1` returns status. |
| `0x58` | `LockMutex` | `X0` mutex handle | Acquires the mutex and returns 0. If another thread owns it, this thread blocks and retries on wake-up. Invalid handles return 1. |
| `0x59` | `UnlockMutex` | `X0` mutex handle | Releases one ownership level. `X0` returns 0 on success, 1 on failure. |
| `0x5A` | `CloseSyncHandle` | `X0` event, semaphore, or mutex handle | Closes a process-owned synchronization handle. `X0` returns 0 on success, 1 on failure. Session handles must use `CloseSession`. |
| `0x60` | `MapMemory` | `X0` base, `X1` size, `X2` permission bits (R=1, W=2, X=4) | Maps memory in the calling process. `X0` returns 0 on success, 1 on failure. Writable-executable mappings are rejected. |
| `0x61` | `UnmapMemory` | `X0` base, `X1` size | Unmaps a process-owned region. `X0` returns 0 on success, 1 on failure. |
| `0x62` | `ProtectMemory` | `X0` base, `X1` size, `X2` permission bits (R=1, W=2, X=4) | Changes permissions for a mapped region. `X0` returns 0 on success, 1 on failure. Writable-executable permissions are rejected. |
| `0x70` | `CreateThread` | `X0` entry PC, `X1` argument, `X2` stack pointer, `X3` priority (0-63) | Creates a ready thread in the calling process. The entry must be executable, the stack pointer 16-byte aligned with a writable byte below its top, and the priority in range. `X0` returns the new thread ID (or 0); `X1` returns status. The scheduler runs it after a yield or when the current thread exits.
| `0x71` | `CreateProcess` | `X0` ELF pointer, `X1` ELF size (1-64 MiB), `X2` stack base, `X3` stack size, `X4` process-name pointer, `X5` name length (1-64 printable ASCII), `X6` initial-thread priority (0-63) | Creates a new process from a bounded static AArch64 ELF already present in the caller's readable memory. The child receives its own address space, mapped ELF segments, stack and initial thread. `X0` returns process ID, `X1` main thread ID, `X2` entry point, and `X3` status (0 success, 1 failure). The child thread becomes eligible for scheduler dispatch; the parent may yield to it. |

The numeric values for `0x10` and `0x1E` preserve the two calls already
exposed by the single-session emulator. The additional calls are Lucid-private
extensions. The synchronization and memory calls operate only on the calling
process's private runtime state; they do not provide Horizon's exact ABI,
priority inheritance, timeout behavior, or memory-management semantics. The private IPC calls use the in-process service registry; the
service name must have been registered by the host.

## Guest HIPC/CMIF boundary

The current guest IPC implementation supports only HIPC Request and
RequestWithContext messages with a bounded raw-data section containing an
aligned SFCI header and payload. It produces an encoded SFCO header plus the
handler response payload. The guest output is copied into the address supplied
in `X3` after validating the provided capacity.

The parser rejects PID/special-header sections, copied or moved handles,
pointer/static/send/receive/exchange descriptors, receive-list descriptors,
domain objects, and unsupported command forms. The implementation is useful
for testing a complete guest-to-registered-service request/response path, but
it is not a general HIPC implementation or a Horizon service manager.

The runtime attaches a `KernelIpcBridge` to its service registry. On process
termination, service sessions are dropped and the runtime removes the
corresponding process-owned handles. A process cannot dispatch or close a
session owned by another process.

## Verification

The `lucid_kernel_runtime_tests` and `lucid_ipc_tests` executables issue real
guest A64 SVC instructions through `Runtime::run_current`. The IPC round-trip
test opens the echo service from guest memory, submits a HIPC/CMIF request,
checks that the SFCO response was written into the guest response buffer, and
closes the returned session handle.

Run an integration demo from a built executable:

```text
lucidswitch2 --kernel-svc-demo
lucidswitch2 --guest-ipc-demo
lucidswitch2 --nso-loader-demo
```

Or select menu option 7 for the kernel SVC demo, option 8 for the guest IPC
round-trip, or option 9 for NSO execution after starting `lucidswitch2.exe`
without arguments. Guest event-wait and process-memory SVCs are covered by the
`lucid_kernel_runtime_tests` suite.

## Deliberate limits

This is a narrow guest-kernel and IPC execution slice, not a general OS ABI.
It does not implement Horizon-compatible syscall numbers, TLS command buffers,
filesystem/path-based process launch, general dynamic linking, wait-all/timeouts,
priority inheritance, HIPC descriptors or domain objects, a broad set of named
Horizon services, filesystem/content services, console audio/input, or guest
GPU/display services. The private CreateProcess call accepts only a bounded
static AArch64 ELF already present in guest memory; it is not a Horizon loader. The current echo service is a host-registered test
service, not a Nintendo service. This does not make existing homebrew binaries
Horizon-compatible and it does not make commercial titles loadable.
