#include "lucid/ipc/cmif.hpp"
#include "lucid/ipc/kernel_bridge.hpp"

#include <array>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
int failures = 0;
void expect(const bool condition, const char* message) {
    if (condition) std::cout << "[PASS] " << message << "\n";
    else { ++failures; std::cerr << "[FAIL] " << message << "\n"; }
}
void write32(std::vector<std::uint8_t>& bytes, const std::size_t offset,
             const std::uint32_t value) {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}
std::vector<std::uint8_t> make_request(
    const std::uint32_t type = 4U, const std::uint32_t version = 0U) {
    // 8-byte HIPC header, 8 bytes of alignment padding, then CMIF header+payload.
    std::vector<std::uint8_t> message(40U, 0U);
    write32(message, 0U, type);
    write32(message, 4U, 8U); // RawData is 8 words (32 bytes).
    write32(message, 16U, lucid::ipc::CmifInputMagic);
    write32(message, 20U, version);
    write32(message, 24U, 7U);
    write32(message, 28U, 0x12345678U);
    write32(message, 32U, 0xAABBCCDDU);
    write32(message, 36U, 0x01020304U);
    return message;
}

void test_parse_and_validate() {
    using namespace lucid::ipc;
    auto message = make_request();
    ParsedRequest request{};
    std::string error;
    expect(parse_raw_cmif_request(message, request, &error),
           "parse a raw-data-only HIPC CMIF request");
    expect(request.type == CommandType::Request &&
           request.version == 0U && request.method_id == 7U &&
           request.token == 0x12345678U && request.payload.size() == 8U,
           "extract command ID, token, version and bounded payload");
    expect(request.payload[0] == 0xDDU && request.payload[1] == 0xCCU &&
           request.payload[4] == 0x04U,
           "preserve raw CMIF parameter bytes");

    expect(parse_raw_cmif_request(make_request(6U, 1U), request, &error) &&
           request.type == CommandType::RequestWithContext && request.version == 1U,
           "accept the context-bearing CMIF request form");

    expect(!parse_raw_cmif_request(std::span<const std::uint8_t>(message.data(), 7U),
                                   request, &error),
           "reject a truncated HIPC header");
    auto damaged = make_request();
    write32(damaged, 0U, 4U | (1U << 16U));
    expect(!parse_raw_cmif_request(damaged, request, &error),
           "reject unsupported HIPC pointer descriptors");
    damaged = make_request();
    write32(damaged, 4U, 0x80000008U);
    expect(!parse_raw_cmif_request(damaged, request, &error),
           "reject unsupported HIPC special headers and handle sections");
    damaged = make_request();
    write32(damaged, 4U, 5U);
    expect(!parse_raw_cmif_request(damaged, request, &error),
           "reject a raw-data section truncated before the CMIF header");
    damaged = make_request();
    write32(damaged, 16U, 0U);
    expect(!parse_raw_cmif_request(damaged, request, &error),
           "reject a CMIF message without the SFCI signature");
    damaged = make_request(4U, 2U);
    expect(!parse_raw_cmif_request(damaged, request, &error),
           "reject an unsupported CMIF version");
}

void test_service_dispatch_and_response() {
    using namespace lucid::ipc;
    ServiceManager manager;
    std::string error;
    expect(manager.register_service("echo", &error),
           "register a named CMIF service");
    expect(!manager.register_service("echo", &error),
           "reject duplicate service registrations");
    expect(!manager.register_command("missing", 1U,
        [](std::span<const std::uint8_t>, std::vector<std::uint8_t>&,
           std::uint32_t&, std::string*) { return true; }, &error),
        "require a service to exist before adding commands");

    expect(manager.register_command("echo", 7U,
        [](std::span<const std::uint8_t> input,
           std::vector<std::uint8_t>& output,
           std::uint32_t& result, std::string*) {
            output.assign(input.begin(), input.end());
            result = 0U;
            return true;
        }, &error), "register a test command handler");
    expect(!manager.register_command("echo", 7U,
        [](std::span<const std::uint8_t>, std::vector<std::uint8_t>&,
           std::uint32_t&, std::string*) { return true; }, &error),
        "reject duplicate command identifiers");

    auto message = make_request();
    ParsedRequest request{};
    Response response{};
    expect(parse_raw_cmif_request(message, request, &error),
           "parse the request before service dispatch");
    expect(manager.dispatch("echo", request, response, &error),
           "dispatch a CMIF method through the service registry");
    expect(response.version == 0U && response.result == 0U &&
           response.token == 0x12345678U &&
           response.payload.size() == request.payload.size() &&
           response.payload[0] == request.payload[0],
           "preserve request context and echo the response payload");

    std::vector<std::uint8_t> encoded;
    expect(encode_cmif_response(response, encoded, &error),
           "encode a bounded CMIF output header and payload");
    expect(encoded.size() == 24U &&
           encoded[0] == 0x53U && encoded[1] == 0x46U &&
           encoded[2] == 0x43U && encoded[3] == 0x4FU,
           "write the SFCO response signature in little-endian form");
    expect(encoded[8] == 0U && encoded[12] == 0x78U &&
           encoded[15] == 0x12U,
           "serialize result code and response token");
    expect(manager.service_count() == 1U &&
           manager.command_count("echo") == 1U,
           "report registered services and methods");
    expect(!manager.dispatch("missing", request, response, &error),
           "reject dispatch to an unregistered service");
    request.method_id = 99U;
    expect(!manager.dispatch("echo", request, response, &error),
           "reject dispatch to an unregistered method");
}

void test_process_scoped_sessions() {
    using namespace lucid::ipc;
    ServiceManager manager;
    std::string error;
    expect(manager.register_service("echo", &error),
           "register a service for session testing");
    expect(manager.register_command("echo", 7U,
        [](std::span<const std::uint8_t> input,
           std::vector<std::uint8_t>& output,
           std::uint32_t& result, std::string*) {
            output.assign(input.begin(), input.end());
            result = 0U;
            return true;
        }, &error), "register the session test command");

    SessionId session = 0U;
    expect(!manager.open_session("echo", 0U, session, &error),
           "reject sessions without a valid guest process owner");
    expect(!manager.open_session("missing", 41U, session, &error),
           "reject opening a session to an unknown service");
    expect(manager.open_session("echo", 41U, session, &error) && session != 0U,
           "open a process-owned service session");

    SessionInfo info{};
    expect(manager.get_session(41U, session, info) &&
           info.id == session && info.owner_process == 41U &&
           info.service_name == "echo",
           "inspect a session only through its owning process");
    expect(!manager.get_session(42U, session, info),
           "prevent another process from inspecting a session");
    expect(!manager.unregister_service("echo", &error),
           "keep a service registered while sessions are active");

    const auto message = make_request();
    ParsedRequest request{};
    Response response{};
    expect(parse_raw_cmif_request(message, request, &error),
           "parse a request for session dispatch");
    expect(!manager.dispatch(42U, session, request, response, &error),
           "prevent cross-process use of a session");
    expect(manager.dispatch(41U, session, request, response, &error) &&
           response.token == request.token &&
           response.payload.size() == request.payload.size(),
           "dispatch a CMIF command through an owned session");

    expect(!manager.close_session(42U, session, &error),
           "prevent cross-process session closure");
    expect(manager.close_session(41U, session, &error) &&
           manager.session_count() == 0U,
           "close a session and release its bounded slot");
    expect(!manager.dispatch(41U, session, request, response, &error),
           "reject dispatch through a closed session");
    expect(!manager.close_session(41U, session, &error),
           "reject closing the same session twice");
    expect(manager.unregister_service("echo", &error),
           "unregister a service after its sessions are closed");
}

void test_session_capacity() {
    using namespace lucid::ipc;
    ServiceManager manager;
    std::string error;
    expect(manager.register_service("echo", &error),
           "register a service for capacity testing");

    std::vector<SessionId> sessions;
    sessions.reserve(MaximumSessions);
    bool all_opened = true;
    for (std::size_t index = 0U; index < MaximumSessions; ++index) {
        SessionId id = 0U;
        if (!manager.open_session("echo", 99U, id, &error)) {
            all_opened = false;
            break;
        }
        sessions.push_back(id);
    }
    expect(all_opened && sessions.size() == MaximumSessions &&
           manager.session_count() == MaximumSessions,
           "allow sessions up to the documented global limit");

    SessionId overflow_id = 0U;
    expect(!manager.open_session("echo", 99U, overflow_id, &error),
           "reject a session beyond the global resource limit");

    for (const SessionId id : sessions)
        (void)manager.close_session(99U, id, nullptr);
    expect(manager.session_count() == 0U,
           "reclaim all session slots after clients close them");
}

void test_handler_failure_is_bounded() {
    using namespace lucid::ipc;
    ServiceManager manager;
    std::string error;
    expect(manager.register_service("fault", &error),
           "register a service for handler-boundary tests");
    expect(manager.register_command("fault", 1U,
        [](std::span<const std::uint8_t>,
           std::vector<std::uint8_t>&,
           std::uint32_t&, std::string*) -> bool {
            throw std::runtime_error("synthetic handler failure");
        }, &error), "register a command that throws");

    ParsedRequest request{};
    request.type = CommandType::Request;
    request.version = 0U;
    request.method_id = 1U;
    Response response{};
    response.token = 0xCAFEBABEU;
    expect(!manager.dispatch("fault", request, response, &error) &&
           error == "synthetic handler failure",
           "contain service-handler exceptions at the dispatch boundary");
    expect(response.token == 0xCAFEBABEU,
           "leave the caller response unchanged after handler failure");

    expect(manager.register_command("fault", 2U,
        [](std::span<const std::uint8_t>,
           std::vector<std::uint8_t>& output,
           std::uint32_t&, std::string*) {
            output.resize(MaximumCmifPayloadSize + 1U);
            return true;
        }, &error), "register a response-size boundary test");
    request.method_id = 2U;
    expect(!manager.dispatch("fault", request, response, &error) &&
           error.find("1 MiB safety limit") != std::string::npos,
           "reject service responses larger than the CMIF payload limit");
}


void test_kernel_ipc_bridge() {
    using namespace lucid::ipc;
    lucid::kernel::Runtime runtime;
    std::string error;
    std::uint32_t first_process = 0U;
    std::uint32_t second_process = 0U;
    expect(runtime.create_process("ipc-client-a", first_process, &error) &&
           runtime.create_process("ipc-client-b", second_process, &error),
           "create isolated guest processes for kernel IPC tests");

    ServiceManager services;
    expect(services.register_service("echo", &error),
           "register a service for kernel IPC integration");
    expect(services.register_command("echo", 7U,
        [](std::span<const std::uint8_t> input,
           std::vector<std::uint8_t>& output,
           std::uint32_t& result, std::string*) {
            output.assign(input.begin(), input.end());
            result = 0U;
            return true;
        }, &error), "register a command for kernel IPC integration");

    KernelIpcBridge bridge(runtime, services);
    std::uint32_t first_handle = 0U;
    std::uint32_t first_extra_handle = 0U;
    std::uint32_t second_handle = 0U;
    expect(bridge.connect(first_process, "echo", first_handle, &error),
           "open a service through the kernel IPC bridge");
    expect(bridge.connect(first_process, "echo", first_extra_handle, &error) &&
           first_handle != first_extra_handle,
           "allow one process to own multiple independent service sessions");
    expect(bridge.connect(second_process, "echo", second_handle, &error) &&
           first_handle != second_handle,
           "give each guest process its own kernel session handle");
    expect(runtime.handle_count() == 3U && services.session_count() == 3U,
           "track every kernel handle alongside its service-side session");

    const auto message = make_request();
    std::vector<std::uint8_t> encoded;
    expect(bridge.dispatch_message(first_process, first_handle,
                                   message, encoded, &error),
           "parse and dispatch a raw HIPC CMIF request through a kernel handle");
    expect(encoded.size() == 24U &&
           encoded[0] == 0x53U && encoded[1] == 0x46U &&
           encoded[2] == 0x43U && encoded[3] == 0x4FU,
           "return a bounded encoded CMIF response from the integrated path");

    Response response{};
    ParsedRequest parsed{};
    expect(parse_raw_cmif_request(message, parsed, &error),
           "parse a request for process-isolation checks");
    expect(!bridge.dispatch(second_process, first_handle, parsed,
                            response, &error),
           "reject another process using the first process's session handle");
    expect(!bridge.close(second_process, first_handle, &error),
           "reject another process closing the first process's session handle");

    lucid::kernel::ProcessInfo terminated{};
    expect(bridge.terminate_process(first_process, &error) &&
           runtime.get_process(first_process, terminated) &&
           terminated.state == lucid::kernel::ProcessState::Terminated &&
           runtime.handle_count() == 1U && services.session_count() == 1U,
           "terminate a process and clean up all of its IPC sessions and handles");
    expect(!bridge.dispatch_message(first_process, first_handle,
                                    message, encoded, &error) &&
           !bridge.dispatch_message(first_process, first_extra_handle,
                                    message, encoded, &error),
           "reject requests through every session handle after process exit");
    expect(bridge.close(second_process, second_handle, &error) &&
           runtime.handle_count() == 0U && services.session_count() == 0U,
           "release the remaining process's handle and service session");
}

void test_guest_ipc_svc_round_trip() {
    using namespace lucid;
    using namespace lucid::ipc;

    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-ipc-client", process, &error),
        "create a guest process for end-to-end IPC SVC testing");

    ServiceManager services;
    expect(services.register_service("echo", &error),
        "register an echo service for guest IPC");
    expect(services.register_command("echo", 7U,
        [](std::span<const std::uint8_t> input,
           std::vector<std::uint8_t>& output,
           std::uint32_t& result, std::string*) {
            output.assign(input.begin(), input.end());
            result = 0U;
            return true;
        }, &error), "register a guest-callable echo method");

    KernelIpcBridge bridge(runtime, services);

    constexpr std::uint64_t code_base = 0x1000U;
    constexpr std::uint64_t name_base = 0x2000U;
    constexpr std::uint64_t request_base = 0x3000U;
    constexpr std::uint64_t response_base = 0x4000U;
    constexpr std::uint64_t stack_base = 0x5000U;
    constexpr std::size_t page_size = 0x1000U;
    expect(runtime.map_process_region(process, code_base, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, name_base, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, request_base, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, response_base, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, stack_base, page_size,
               core::MemoryPermission::ReadWrite, &error),
        "map separate guest code, service name, request, response and stack regions");

    const std::array<std::uint8_t, 4U> service_name{'e','c','h','o'};
    const auto request = make_request();
    expect(runtime.write_process_memory(process, name_base, service_name, &error) &&
           runtime.protect_process_region(process, name_base, page_size,
               core::MemoryPermission::Read, &error),
        "write and protect the guest service name");
    expect(runtime.write_process_memory(process, request_base, request, &error),
        "write an actual HIPC/CMIF echo request into guest memory");

    const std::array<std::uint32_t, 13U> instructions{
        0xD2840000U, // MOVZ X0,#0x2000 (service-name pointer)
        0xD2800081U, // MOVZ X1,#4 (service-name length)
        0xD4000841U, // SVC #0x42: Lucid ConnectToService
        0xAA0003E5U, // MOV X5,X0 (keep the returned session handle)
        0xAA0503E0U, // MOV X0,X5
        0xD2860001U, // MOVZ X1,#0x3000 (request pointer)
        0xD2800502U, // MOVZ X2,#40 (request bytes)
        0xD2880003U, // MOVZ X3,#0x4000 (response pointer)
        0xD2801004U, // MOVZ X4,#128 (response capacity)
        0xD4000801U, // SVC #0x40: Lucid SendSyncRequest
        0xAA0503E0U, // MOV X0,X5
        0xD4000821U, // SVC #0x41: Lucid CloseSession
        0x14000000U  // B .
    };
    std::array<std::uint8_t, instructions.size() * 4U> code{};
    for (std::size_t index = 0U; index < instructions.size(); ++index) {
        for (std::size_t byte = 0U; byte < 4U; ++byte) {
            code[index * 4U + byte] = static_cast<std::uint8_t>(
                (instructions[index] >> (byte * 8U)) & 0xFFU);
        }
    }
    expect(runtime.write_process_memory(process, code_base, code, &error) &&
           runtime.protect_process_region(process, code_base, page_size,
               core::MemoryPermission::Read | core::MemoryPermission::Execute,
               &error),
        "install a read-only executable guest IPC caller");

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    expect(runtime.create_thread(process, code_base, stack_base + page_size,
               10U, 0U, thread, &error) &&
           runtime.schedule_next(scheduled, &error) && scheduled == thread,
        "schedule the guest thread that performs the IPC call");

    kernel::ThreadRunReport report{};
    expect(runtime.run_current(instructions.size(), report, &error),
        "execute service-open, IPC-send, and session-close SVCs from guest A64 code");
    kernel::ThreadInfo info{};
    expect(runtime.get_thread(thread, info) &&
           report.instructions_executed == instructions.size() &&
           report.instruction_budget_exhausted &&
           info.context.x[0] == 0U && info.context.x[1] == 24U &&
           info.context.system_registers.current_el() == 0U,
        "return successful guest IPC status and response length to EL0");

    std::array<std::uint8_t, 24U> response{};
    expect(runtime.read_process_memory(process, response_base, response, &error),
        "read the CMIF response from guest process memory");
    expect(response[0] == 0x53U && response[1] == 0x46U &&
           response[2] == 0x43U && response[3] == 0x4FU &&
           response[8] == 0U && response[12] == 0x78U &&
           response[13] == 0x56U && response[14] == 0x34U &&
           response[15] == 0x12U &&
           response[16] == 0xDDU && response[17] == 0xCCU &&
           response[20] == 0x04U,
        "write the encoded SFCO echo response, token and payload into guest memory");
    expect(runtime.handle_count() == 0U && services.session_count() == 0U,
        "close the service session and its process-owned kernel handle from guest code");
}

} // namespace

int main() {
    test_parse_and_validate();
    test_service_dispatch_and_response();
    test_process_scoped_sessions();
    test_session_capacity();
    test_handler_failure_is_bounded();
    test_kernel_ipc_bridge();
    test_guest_ipc_svc_round_trip();
    if (failures != 0) {
        std::cerr << failures << " HIPC/CMIF tests failed.\n";
        return 1;
    }
    std::cout << "All HIPC/CMIF tests passed.\n";
    return 0;
}
