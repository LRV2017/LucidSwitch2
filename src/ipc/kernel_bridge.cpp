#include "lucid/ipc/kernel_bridge.hpp"

#include <string_view>
#include <utility>

namespace lucid::ipc {
namespace {

void set_error(std::string* error, const std::string_view message) {
    if (error != nullptr) error->assign(message);
}

} // namespace

KernelIpcBridge::KernelIpcBridge(
    kernel::Runtime& runtime, ServiceManager& services) noexcept
    : runtime_(runtime), services_(services) {
    runtime_.attach_ipc_bridge(this);
}

KernelIpcBridge::~KernelIpcBridge() {
    runtime_.detach_ipc_bridge(this);
}

std::size_t KernelIpcBridge::close_process_sessions(
    const std::uint32_t process_id) noexcept {
    return services_.close_process_sessions(process_id);
}

bool KernelIpcBridge::connect(
    const std::uint32_t process_id, const std::string_view service_name,
    std::uint32_t& handle, std::string* error) {
    SessionId session_id = 0U;
    if (!services_.open_session(service_name, process_id, session_id, error))
        return false;

    std::uint32_t candidate_handle = 0U;
    if (!runtime_.create_handle(process_id, kernel::KernelObjectType::Session,
                                session_id, candidate_handle, error)) {
        // Roll back the service-side session if the process cannot own a
        // corresponding kernel handle.
        (void)services_.close_session(process_id, session_id, nullptr);
        return false;
    }
    handle = candidate_handle;
    return true;
}

bool KernelIpcBridge::close(
    const std::uint32_t process_id, const std::uint32_t handle,
    std::string* error) {
    std::uint64_t session_id = 0U;
    if (!runtime_.resolve_handle(process_id, handle,
            kernel::KernelObjectType::Session, session_id)) {
        set_error(error, "The process does not own a valid IPC session handle.");
        return false;
    }
    if (!services_.close_session(process_id, session_id, error))
        return false;
    if (!runtime_.close_handle(process_id, handle)) {
        set_error(error, "The service session closed, but its kernel handle could not be released.");
        return false;
    }
    return true;
}

bool KernelIpcBridge::terminate_process(
    const std::uint32_t process_id, std::string* error) {
    kernel::ProcessInfo process{};
    if (!runtime_.get_process(process_id, process)) {
        set_error(error, "The guest process does not exist.");
        return false;
    }

    // Runtime termination drops process-owned kernel handles. Close the
    // service-side sessions first so neither half of the IPC capability leaks.
    (void)close_process_sessions(process_id);
    return runtime_.terminate_process(process_id, error);
}

bool KernelIpcBridge::dispatch(
    const std::uint32_t process_id, const std::uint32_t handle,
    const ParsedRequest& request, Response& response, std::string* error) const {
    std::uint64_t session_id = 0U;
    if (!runtime_.resolve_handle(process_id, handle,
            kernel::KernelObjectType::Session, session_id)) {
        set_error(error, "The process does not own a valid IPC session handle.");
        return false;
    }
    return services_.dispatch(process_id, session_id, request, response, error);
}

bool KernelIpcBridge::dispatch_message(
    const std::uint32_t process_id, const std::uint32_t handle,
    const std::span<const std::uint8_t> hipc_message,
    std::vector<std::uint8_t>& cmif_response, std::string* error) const {
    ParsedRequest request{};
    if (!parse_raw_cmif_request(hipc_message, request, error)) return false;

    Response response{};
    if (!dispatch(process_id, handle, request, response, error)) return false;

    std::vector<std::uint8_t> candidate;
    if (!encode_cmif_response(response, candidate, error)) return false;
    cmif_response = std::move(candidate);
    return true;
}

} // namespace lucid::ipc
