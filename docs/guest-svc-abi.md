# Lucid guest SVC test ABI

This document specifies the small system-call interface that is now connected
to the scheduled guest-process execution path.

**This is Lucid's private test ABI. It is not Horizon OS, Nintendo Switch, or
Switch 2 syscall compatibility.** The immediate values below are implemented
for original test programs and the repository's own smoke tests. They must not
be described as real Horizon syscall definitions.

## Calling convention

A guest running at EL0 executes an AArch64 `SVC #imm16` instruction. The CPU
exception path records the immediate in `ESR_EL1`, the next guest PC in
`ELR_EL1`, and the caller's PSTATE in `SPSR_EL1`. The process runtime checks
that the exception is an EL0 SVC before dispatching a supported call.

For a returning call, the result is placed in `X0` and the saved exception
state is restored before the same guest thread resumes at EL0. Calls that
change scheduling or terminate the thread update the runtime's real scheduler
state. Unknown SVCs are not silently accepted: they remain at the guest's
configured EL1 exception vector.

## Implemented calls

| Immediate | Name | Result / behavior |
|---:|---|---|
| `0x01` | `ExitThread` | Terminates the calling thread and dispatches the next ready thread, if one exists. `X0` is currently ignored. |
| `0x02` | `GetProcessId` | Returns the calling process ID in `X0`. |
| `0x03` | `GetThreadId` | Returns the calling thread ID in `X0`. |
| `0x04` | `YieldThread` | Returns from the exception and yields to the priority/FIFO scheduler. |
| `0x10` | `GetCurrentProcessorNumber` | Returns virtual processor 0 in `X0`; this process runtime currently schedules one CPU context at a time. |
| `0x1E` | `GetSystemTick` | Returns the runtime's deterministic tick count in `X0`. One tick is added per retired guest instruction executed by this runtime instance. |

The numeric values for `0x10` and `0x1E` preserve the two calls already
exposed by the single-session emulator. The additional `0x01` through `0x04`
calls are Lucid-private extensions.

## Verification

The `lucid_kernel_runtime_tests` executable verifies guest code that issues
process-ID, thread-ID, processor-number, tick, exit-thread, and yield SVCs.
Those tests execute through `Runtime::run_current`, the same process-owned
memory, block cache, exception state, and scheduler used by the static ELF
homebrew process runner.

Run the integration demo from a built executable:

```text
lucidswitch2 --kernel-svc-demo
```

Or select menu option 7 after starting `lucidswitch2.exe` without arguments.

## Deliberate limits

This is a narrow guest-kernel execution slice, not a general OS ABI. It does
not yet implement guest user-memory arguments, wait-for-multiple-object calls,
guest-visible handles, process creation, virtual-memory syscalls, TLS setup,
thread creation from guest code, IPC submission, filesystem calls, audio/input
services, or GPU/display services. It does not make existing homebrew binaries
Horizon-compatible and it does not make commercial titles loadable.
