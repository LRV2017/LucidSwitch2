#pragma once

#include "lucid/ipc/cmif.hpp"
#include "lucid/kernel/runtime.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace lucid::ipc {

// Joins the host-side service router to process-local kernel Session handles.
// This is an integration seam for later SVC/TLS work, not a Horizon ABI.
class KernelIpcBridge final {
public:
    KernelIpcBridge(kernel::Runtime& runtime, ServiceManager& services) noexcept;
    ~KernelIpcBridge();

    [[nodiscard]] bool connect(
        std::uint32_t process_id, std::string_view service_name,
        std::uint32_t& handle, std::string* error = nullptr);
    [[nodiscard]] bool close(
        std::uint32_t process_id, std::uint32_t handle,
        std::string* error = nullptr);
    [[nodiscard]] std::size_t close_process_sessions(
        std::uint32_t process_id) noexcept;
    [[nodiscard]] bool terminate_process(
        std::uint32_t process_id, std::string* error = nullptr);
    [[nodiscard]] bool dispatch(
        std::uint32_t process_id, std::uint32_t handle,
        const ParsedRequest& request, Response& response,
        std::string* error = nullptr) const;
    [[nodiscard]] bool dispatch_message(
        std::uint32_t process_id, std::uint32_t handle,
        std::span<const std::uint8_t> hipc_message,
        std::vector<std::uint8_t>& cmif_response,
        std::string* error = nullptr) const;

private:
    kernel::Runtime& runtime_;
    ServiceManager& services_;
};

} // namespace lucid::ipc
