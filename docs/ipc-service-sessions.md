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
implementations are not included. The process-scoped session router is not
wired into the guest CPU or kernel runtime yet.

## Validation

The `lucid_ipc_tests` CTest target verifies the session and dispatch contracts.
The CI build compiles and runs the test target on Windows, Linux, and macOS.

A passing test demonstrates this host-side contract only. It does not establish
Horizon service compatibility or the ability to boot console software.
