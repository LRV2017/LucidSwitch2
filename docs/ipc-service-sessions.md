# Bounded IPC service sessions

## Purpose

This milestone adds a host-side session lifecycle to the existing raw-data-only
HIPC/CMIF foundation. It gives future guest SVC and TLS command-buffer work a
place to connect clients to services without treating a service name alone as
an authorization boundary.

## Implemented

- A bounded registry of up to 64 named services.
- A bounded global table of up to 4,096 open sessions.
- Monotonically allocated, nonzero 64-bit session identifiers.
- Every session is bound to one nonzero guest process ID and one registered service.
- Session lookup, dispatch, and close operations verify the owning process.
- A service cannot be unregistered while any session to it is open.
- Closed sessions are removed immediately; stale identifiers are rejected.
- Process-exit cleanup removes all sessions owned by a process. `KernelIpcBridge::terminate_process` performs that cleanup before the kernel runtime terminates the process and drops its handles.
- Dispatch validates the CMIF request type/version and the 1 MiB payload limit.
- Service handlers are copied before invocation, exceptions are contained at the
  dispatch boundary, and responses larger than 1 MiB are rejected without
  replacing the caller's response object.
- Tests cover owner isolation, service lifetime, stale sessions, capacity limits,
  handler exceptions, and oversized responses.

## Current boundary

This is an emulator-local host abstraction. Session IDs are not Horizon kernel
handles, and the manager is not binary- or ABI-compatible with Nintendo's
service manager. The current parser still accepts only raw-data-only HIPC
Request and RequestWithContext frames. It does not parse PID/special headers,
copy/move handles, pointer/static/send/receive/exchange descriptors, or
receive-list descriptors.

CMIF domain headers, domain object IDs, TIPC, service-port registration ABI,
guest TLS command buffers, SVC SendSyncRequest/ReplyAndReceive integration,
cross-process handle transfer, service permissions, and named Horizon service
implementations are not included. The session router can now be joined to the kernel's process-local typed handle
 table through `KernelIpcBridge`. The bridge supports connect, owner-checked
 dispatch, raw-data-only request parsing, CMIF response encoding, and close with
 paired service-session/kernel-handle cleanup. The bridge remains a host-side
 API: no guest SVC, TLS command buffer, or guest ABI calls it yet.

## Validation

The `lucid_ipc_tests` CTest target verifies the session and dispatch contracts.
The CI build compiles and runs the test target on Windows, Linux, and macOS.

A passing test demonstrates this host-side contract only. It does not establish
Horizon service compatibility or the ability to boot console software.
