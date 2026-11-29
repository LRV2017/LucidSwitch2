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

The numeric values for `0x10` and `0x1E` preserve the two calls already
exposed by the single-session emulator. The additional calls are Lucid-private
extensions. The private IPC calls use the in-process service registry; the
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

Run either integration demo from a built executable:

```text
lucidswitch2 --kernel-svc-demo
lucidswitch2 --guest-ipc-demo
```

Or select menu option 7 for the kernel SVC demo and option 8 for the guest IPC
round-trip after starting `lucidswitch2.exe` without arguments.

## Deliberate limits

This is a narrow guest-kernel and IPC execution slice, not a general OS ABI.
It does not implement Horizon-compatible syscall numbers, TLS command buffers,
thread creation or process creation from guest code, guest-visible event/
semaphore/mutex wait SVCs, HIPC descriptors or domain objects, a broad set of
named Horizon services, filesystem/content services, console audio/input, or
guest GPU/display services. The current echo service is a host-registered test
service, not a Nintendo service. This does not make existing homebrew binaries
Horizon-compatible and it does not make commercial titles loadable.
