#include "lucid/ipc/cmif.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <limits>
#include <new>
#include <utility>

namespace lucid::ipc {
namespace {

void set_error(std::string* error, const std::string_view message) {
    if (error != nullptr) error->assign(message);
}

std::uint32_t read_u32(
    const std::span<const std::uint8_t> bytes, const std::size_t offset) noexcept {
    return static_cast<std::uint32_t>(bytes[offset]) |
           (static_cast<std::uint32_t>(bytes[offset + 1U]) << 8U) |
           (static_cast<std::uint32_t>(bytes[offset + 2U]) << 16U) |
           (static_cast<std::uint32_t>(bytes[offset + 3U]) << 24U);
}

void write_u32(std::vector<std::uint8_t>& bytes,
               const std::size_t offset, const std::uint32_t value) noexcept {
    bytes[offset] = static_cast<std::uint8_t>(value & 0xFFU);
    bytes[offset + 1U] = static_cast<std::uint8_t>((value >> 8U) & 0xFFU);
    bytes[offset + 2U] = static_cast<std::uint8_t>((value >> 16U) & 0xFFU);
    bytes[offset + 3U] = static_cast<std::uint8_t>((value >> 24U) & 0xFFU);
}

bool valid_service_name(const std::string_view name) noexcept {
    if (name.empty() || name.size() > 8U) return false;
    return std::all_of(name.begin(), name.end(), [](const unsigned char ch) {
        return std::isalnum(ch) != 0 || ch == '-' || ch == '_' || ch == ':';
    });
}

} // namespace

bool parse_raw_cmif_request(
    const std::span<const std::uint8_t> message,
    ParsedRequest& output, std::string* error) {
    if (message.size() < HipcHeaderSize) {
        set_error(error, "The HIPC message is shorter than its 8-byte header.");
        return false;
    }

    const std::uint32_t header0 = read_u32(message, 0U);
    const std::uint32_t header1 = read_u32(message, 4U);
    const auto type = static_cast<CommandType>(header0 & 0xFFFFU);
    const unsigned pointer_count = (header0 >> 16U) & 0xFU;
    const unsigned send_count = (header0 >> 20U) & 0xFU;
    const unsigned receive_count = (header0 >> 24U) & 0xFU;
    const unsigned exchange_count = (header0 >> 28U) & 0xFU;
    const std::uint32_t raw_word_count = header1 & 0x3FFU;
    const unsigned receive_list_count = (header1 >> 10U) & 0xFU;
    const unsigned reserved = (header1 >> 14U) & 0x3FU;
    const unsigned receive_list_offset = (header1 >> 20U) & 0x7FFU;
    const bool has_special_header = (header1 & 0x80000000U) != 0U;

    if (type != CommandType::Request &&
        type != CommandType::RequestWithContext) {
        set_error(error, "Only CMIF Request and RequestWithContext messages are supported.");
        return false;
    }
    if (pointer_count != 0U || send_count != 0U ||
        receive_count != 0U || exchange_count != 0U ||
        receive_list_count != 0U || receive_list_offset != 0U ||
        reserved != 0U || has_special_header) {
        set_error(error, "This parser accepts raw-data-only HIPC frames without descriptors or handles.");
        return false;
    }

    const std::uint64_t raw_size =
        static_cast<std::uint64_t>(raw_word_count) * 4U;
    const std::uint64_t raw_end =
        static_cast<std::uint64_t>(HipcHeaderSize) + raw_size;
    if (raw_word_count == 0U || raw_end > message.size()) {
        set_error(error, "The HIPC raw-data section is empty or extends beyond the supplied message.");
        return false;
    }

    constexpr std::size_t Alignment = 16U;
    const std::size_t raw_begin = HipcHeaderSize;
    const std::size_t cmif_offset =
        (raw_begin + (Alignment - 1U)) & ~(Alignment - 1U);
    if (raw_end < cmif_offset ||
        raw_end - cmif_offset < CmifHeaderSize) {
        set_error(error, "The HIPC raw-data section cannot contain an aligned CMIF header.");
        return false;
    }

    const std::span<const std::uint8_t> view = message;
    if (read_u32(view, cmif_offset) != CmifInputMagic) {
        set_error(error, "The aligned CMIF input header does not contain the SFCI signature.");
        return false;
    }
    const std::uint32_t version = read_u32(view, cmif_offset + 4U);
    if (version > 1U ||
        (type == CommandType::Request && version != 0U) ||
        (type == CommandType::RequestWithContext && version != 1U)) {
        set_error(error, "The CMIF version does not match the request command type.");
        return false;
    }

    ParsedRequest candidate{};
    candidate.type = type;
    candidate.version = version;
    candidate.method_id = read_u32(view, cmif_offset + 8U);
    candidate.token = read_u32(view, cmif_offset + 12U);
    const std::size_t payload_offset = cmif_offset + CmifHeaderSize;
    const std::size_t payload_size =
        static_cast<std::size_t>(raw_end) - payload_offset;
    if (payload_size > MaximumCmifPayloadSize) {
        set_error(error, "The CMIF payload exceeds the 1 MiB safety limit.");
        return false;
    }
    candidate.payload = view.subspan(payload_offset, payload_size);
    output = candidate;
    return true;
}

bool encode_cmif_response(
    const Response& response, std::vector<std::uint8_t>& output,
    std::string* error) {
    if (response.version > 1U ||
        response.payload.size() > MaximumCmifPayloadSize ||
        response.payload.size() >
            std::numeric_limits<std::size_t>::max() - CmifHeaderSize) {
        set_error(error, "The CMIF response version or payload size is unsupported.");
        return false;
    }
    try {
        std::vector<std::uint8_t> candidate(CmifHeaderSize + response.payload.size(), 0U);
        write_u32(candidate, 0U, CmifOutputMagic);
        write_u32(candidate, 4U, response.version);
        write_u32(candidate, 8U, response.result);
        write_u32(candidate, 12U, response.token);
        std::copy(response.payload.begin(), response.payload.end(),
                  candidate.begin() + static_cast<std::ptrdiff_t>(CmifHeaderSize));
        output = std::move(candidate);
    } catch (const std::bad_alloc&) {
        set_error(error, "Not enough host memory to encode the CMIF response.");
        return false;
    }
    return true;
}

bool ServiceManager::register_service(
    const std::string_view service_name, std::string* error) {
    if (!valid_service_name(service_name)) {
        set_error(error, "Service names must contain 1-8 ASCII letters, digits, '-', '_' or ':'.");
        return false;
    }
    if (services_.size() >= MaximumServices) {
        set_error(error, "The bounded service registry is full.");
        return false;
    }
    try {
        const auto [iterator, inserted] =
            services_.try_emplace(std::string(service_name));
        (void)iterator;
        if (!inserted) {
            set_error(error, "The service name is already registered.");
            return false;
        }
    } catch (const std::bad_alloc&) {
        set_error(error, "Not enough host memory to register the service.");
        return false;
    }
    return true;
}

bool ServiceManager::unregister_service(
    const std::string_view service_name, std::string* error) {
    const auto service = services_.find(service_name);
    if (service == services_.end()) {
        set_error(error, "The service is not registered.");
        return false;
    }
    const auto has_live_session = std::any_of(
        sessions_.begin(), sessions_.end(),
        [service_name](const auto& entry) {
            return entry.second.service_name == service_name;
        });
    if (has_live_session) {
        set_error(error, "A service cannot be unregistered while sessions are open.");
        return false;
    }
    services_.erase(service);
    return true;
}

bool ServiceManager::register_command(
    const std::string_view service_name, const std::uint32_t method_id,
    Handler handler, std::string* error) {
    const auto service = services_.find(service_name);
    if (service == services_.end()) {
        set_error(error, "Register the service before adding its commands.");
        return false;
    }
    if (!handler) {
        set_error(error, "A CMIF command requires a valid handler.");
        return false;
    }
    try {
        const auto [iterator, inserted] =
            service->second.emplace(method_id, std::move(handler));
        (void)iterator;
        if (!inserted) {
            set_error(error, "The method identifier is already registered for this service.");
            return false;
        }
    } catch (const std::bad_alloc&) {
        set_error(error, "Not enough host memory to register the command.");
        return false;
    }
    return true;
}

bool ServiceManager::open_session(
    const std::string_view service_name, const std::uint32_t owner_process,
    SessionId& session_id, std::string* error) {
    if (owner_process == 0U) {
        set_error(error, "IPC sessions must belong to a nonzero guest process ID.");
        return false;
    }
    if (services_.find(service_name) == services_.end()) {
        set_error(error, "The requested service is not registered.");
        return false;
    }
    if (sessions_.size() >= MaximumSessions) {
        set_error(error, "The bounded IPC session table is full.");
        return false;
    }
    if (next_session_id_ == 0U ||
        next_session_id_ == std::numeric_limits<SessionId>::max()) {
        set_error(error, "The IPC session identifier space is exhausted.");
        return false;
    }

    try {
        SessionInfo candidate{};
        candidate.id = next_session_id_;
        candidate.owner_process = owner_process;
        candidate.service_name.assign(service_name);
        const auto [iterator, inserted] =
            sessions_.emplace(candidate.id, std::move(candidate));
        if (!inserted) {
            set_error(error, "The IPC session identifier is already in use.");
            return false;
        }
        session_id = iterator->first;
        ++next_session_id_;
    } catch (const std::bad_alloc&) {
        set_error(error, "Not enough host memory to open an IPC session.");
        return false;
    }
    return true;
}

bool ServiceManager::close_session(
    const std::uint32_t owner_process, const SessionId session_id,
    std::string* error) {
    const auto session = sessions_.find(session_id);
    if (session == sessions_.end()) {
        set_error(error, "The IPC session does not exist or has already been closed.");
        return false;
    }
    if (owner_process == 0U || session->second.owner_process != owner_process) {
        set_error(error, "A guest process cannot close another process's IPC session.");
        return false;
    }
    sessions_.erase(session);
    return true;
}

bool ServiceManager::get_session(
    const std::uint32_t owner_process, const SessionId session_id,
    SessionInfo& output) const {
    const auto session = sessions_.find(session_id);
    if (session == sessions_.end() || owner_process == 0U ||
        session->second.owner_process != owner_process) return false;
    output = session->second;
    return true;
}

std::size_t ServiceManager::close_process_sessions(
    const std::uint32_t owner_process) noexcept {
    if (owner_process == 0U) return 0U;
    std::size_t closed = 0U;
    for (auto session = sessions_.begin(); session != sessions_.end();) {
        if (session->second.owner_process == owner_process) {
            session = sessions_.erase(session);
            ++closed;
        } else {
            ++session;
        }
    }
    return closed;
}

bool ServiceManager::dispatch(
    const std::string_view service_name, const ParsedRequest& request,
    Response& response, std::string* error) const {
    if (request.type != CommandType::Request &&
        request.type != CommandType::RequestWithContext) {
        set_error(error, "The request command type is not dispatchable.");
        return false;
    }
    if (request.version > 1U ||
        (request.type == CommandType::Request && request.version != 0U) ||
        (request.type == CommandType::RequestWithContext && request.version != 1U)) {
        set_error(error, "The CMIF request version does not match its command type.");
        return false;
    }
    if (request.payload.size() > MaximumCmifPayloadSize) {
        set_error(error, "The CMIF request payload exceeds the 1 MiB safety limit.");
        return false;
    }

    const auto service = services_.find(service_name);
    if (service == services_.end()) {
        set_error(error, "The requested service is not registered.");
        return false;
    }
    const auto command = service->second.find(request.method_id);
    if (command == service->second.end()) {
        set_error(error, "The requested method is not registered by this service.");
        return false;
    }

    Handler handler;
    try {
        handler = command->second;
    } catch (const std::bad_alloc&) {
        set_error(error, "Not enough host memory to prepare the CMIF command handler.");
        return false;
    }

    Response candidate{};
    candidate.version = request.version;
    candidate.token = request.token;
    std::string handler_error;
    try {
        if (!handler(request.payload, candidate.payload,
                     candidate.result, &handler_error)) {
            set_error(error, handler_error.empty()
                ? std::string_view{"The CMIF command handler rejected the request."}
                : std::string_view{handler_error});
            return false;
        }
    } catch (const std::bad_alloc&) {
        set_error(error, "The CMIF command handler exhausted host memory.");
        return false;
    } catch (const std::exception& exception) {
        set_error(error, exception.what());
        return false;
    } catch (...) {
        set_error(error, "The CMIF command handler raised an unknown exception.");
        return false;
    }

    if (candidate.payload.size() > MaximumCmifPayloadSize) {
        set_error(error, "The CMIF command response exceeds the 1 MiB safety limit.");
        return false;
    }
    response = std::move(candidate);
    return true;
}

bool ServiceManager::dispatch(
    const std::uint32_t owner_process, const SessionId session_id,
    const ParsedRequest& request, Response& response, std::string* error) const {
    const auto session = sessions_.find(session_id);
    if (session == sessions_.end()) {
        set_error(error, "The IPC session does not exist or has already been closed.");
        return false;
    }
    if (owner_process == 0U || session->second.owner_process != owner_process) {
        set_error(error, "A guest process cannot use another process's IPC session.");
        return false;
    }

    // Copy the name before invoking arbitrary service code. A handler may
    // mutate unrelated host state, but the session lookup remains stable.
    const std::string service_name = session->second.service_name;
    return dispatch(service_name, request, response, error);
}

std::size_t ServiceManager::service_count() const noexcept {
    return services_.size();
}

std::size_t ServiceManager::session_count() const noexcept {
    return sessions_.size();
}

std::size_t ServiceManager::command_count(
    const std::string_view service_name) const noexcept {
    const auto service = services_.find(service_name);
    return service == services_.end() ? 0U : service->second.size();
}

} // namespace lucid::ipc
