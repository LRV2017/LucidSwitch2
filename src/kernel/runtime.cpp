#include "lucid/kernel/runtime.hpp"
#include "lucid/arch/system_registers.hpp"
#include "lucid/ipc/kernel_bridge.hpp"
#include <vector>

#include <algorithm>

#include <limits>
#include <new>
#include <utility>

namespace lucid::kernel {
namespace {
void set_error(std::string* error, const char* message) {
    if (error != nullptr) *error = message;
}
} // namespace

void Runtime::attach_ipc_bridge(ipc::KernelIpcBridge* bridge) noexcept {
    ipc_bridge_ = bridge;
}

void Runtime::detach_ipc_bridge(
    const ipc::KernelIpcBridge* bridge) noexcept {
    if (ipc_bridge_ == bridge) ipc_bridge_ = nullptr;
}

bool Runtime::process_is_active(const std::uint32_t id) const noexcept {
    const auto found = processes_.find(id);
    return found != processes_.end() && found->second.state == ProcessState::Active;
}

bool Runtime::create_process(
    const std::string& name, std::uint32_t& process_id, std::string* error) {
    if (name.empty() || name.size() > 64U) {
        set_error(error, "Process names must contain between 1 and 64 characters.");
        return false;
    }
    if (processes_.size() >= MaximumProcesses ||
        next_process_id_ == std::numeric_limits<std::uint32_t>::max()) {
        set_error(error, "The bounded process table is full.");
        return false;
    }
    const std::uint32_t new_id = next_process_id_++;
    try {
        ProcessInfo process{};
        process.id = new_id;
        process.name = name;
        process.state = ProcessState::Active;
        auto memory = std::make_unique<core::MemoryBus>();
        processes_.emplace(new_id, std::move(process));
        process_address_spaces_.emplace(new_id,
            ProcessAddressSpace{std::move(memory), 0U});
    } catch (const std::bad_alloc&) {
        processes_.erase(new_id);
        process_address_spaces_.erase(new_id);
        set_error(error, "Not enough host memory to create the process address space.");
        return false;
    }
    process_id = new_id;
    return true;
}

bool Runtime::enqueue_ready(ThreadInfo& thread, std::string* error) {
    if (next_ready_order_ == std::numeric_limits<std::uint64_t>::max()) {
        set_error(error, "The scheduler ready-order counter is exhausted.");
        return false;
    }
    thread.state = ThreadState::Ready;
    thread.wait_key = 0U;
    thread.ready_order = next_ready_order_++;
    return true;
}

bool Runtime::create_thread(
    const std::uint32_t process_id, const std::uint64_t entry_point,
    const std::uint64_t stack_pointer, const std::uint8_t priority,
    const std::uint64_t argument, std::uint32_t& thread_id,
    std::string* error) {
    if (!process_is_active(process_id)) {
        set_error(error, "The target process does not exist or has terminated.");
        return false;
    }
    if (entry_point == 0U || (entry_point & 3U) != 0U) {
        set_error(error, "Thread entry points must be nonzero and 4-byte aligned.");
        return false;
    }
    if (stack_pointer == 0U || (stack_pointer & 0xFULL) != 0U) {
        set_error(error, "Thread stack pointers must be nonzero and 16-byte aligned.");
        return false;
    }
    if (threads_.size() >= MaximumThreads ||
        next_thread_id_ == std::numeric_limits<std::uint32_t>::max()) {
        set_error(error, "The bounded thread table is full.");
        return false;
    }
    if (next_ready_order_ == std::numeric_limits<std::uint64_t>::max()) {
        set_error(error, "The scheduler ready-order counter is exhausted.");
        return false;
    }
    ThreadInfo thread{};
    thread.id = next_thread_id_++;
    thread.process_id = process_id;
    thread.context.program_counter = entry_point;
    thread.context.sp = stack_pointer;
    thread.context.x[0] = argument;
    thread.priority = priority;
    thread.ready_order = next_ready_order_++;
    thread.state = ThreadState::Ready;
    thread_id = thread.id;
    threads_.emplace(thread.id, std::move(thread));
    return true;
}

bool Runtime::dispatch_ready(std::uint32_t& thread_id) {
    ThreadInfo* selected = nullptr;
    for (auto& [id, thread] : threads_) {
        (void)id;
        if (thread.state != ThreadState::Ready) continue;
        if (selected == nullptr ||
            thread.priority < selected->priority ||
            (thread.priority == selected->priority &&
             thread.ready_order < selected->ready_order)) {
            selected = &thread;
        }
    }
    if (selected == nullptr) {
        current_thread_id_ = 0U;
        thread_id = 0U;
        return true;
    }
    selected->state = ThreadState::Running;
    current_thread_id_ = selected->id;
    thread_id = selected->id;
    return true;
}

bool Runtime::schedule_next(
    std::uint32_t& thread_id, std::string* error) {
    if (current_thread_id_ != 0U) {
        auto current = threads_.find(current_thread_id_);
        if (current == threads_.end() ||
            current->second.state != ThreadState::Running) {
            set_error(error, "The scheduler current-thread state is inconsistent.");
            return false;
        }
        if (!enqueue_ready(current->second, error)) return false;
        current_thread_id_ = 0U;
    }
    return dispatch_ready(thread_id);
}

bool Runtime::run_current(core::MemoryBus& memory,
    const std::uint64_t instruction_budget, ThreadRunReport& report,
    std::string* error) {
    report = {};
    if (current_thread_id_ == 0U || instruction_budget == 0U) {
        set_error(error, "Running a guest thread requires a scheduled thread and a nonzero instruction budget.");
        return false;
    }
    const auto found = threads_.find(current_thread_id_);
    if (found == threads_.end() || found->second.state != ThreadState::Running ||
        !process_is_active(found->second.process_id)) {
        set_error(error, "The current guest-thread state is invalid.");
        return false;
    }
    return run_thread_with_services(found->second, memory,
        shared_execution_caches_[found->second.process_id],
        instruction_budget, report, error);
}

bool Runtime::run_thread_with_services(ThreadInfo& thread,
    core::MemoryBus& memory, cpu::A64BlockCache& cache,
    const std::uint64_t instruction_budget, ThreadRunReport& report,
    std::string* error) {
    report = {};
    if (instruction_budget == 0U) {
        set_error(error, "The guest instruction budget must be nonzero.");
        return false;
    }

    std::uint64_t remaining = instruction_budget;
    while (remaining != 0U && current_thread_id_ == thread.id &&
           thread.state == ThreadState::Running) {
        const cpu::A64BlockRunReport execution =
            cache.run(thread.context, memory, remaining);
        report.instructions_executed += execution.instructions_executed;
        remaining -= execution.instructions_executed;
        guest_tick_counter_ += execution.instructions_executed;
        report.stop_reason = execution.stop_reason;
        thread.last_step_result = execution.stop_reason;

        if (execution.stop_reason == cpu::StepResult::ExceptionTaken) {
            auto& registers = thread.context.system_registers;
            const std::uint64_t syndrome =
                registers.read(arch::SystemRegister::ESR_EL1);
            const std::uint64_t exception_class = (syndrome >> 26U) & 0x3FU;
            const std::uint64_t saved_pstate =
                registers.read(arch::SystemRegister::SPSR_EL1);
            const bool guest_el0_svc =
                registers.current_el() == 1U &&
                exception_class == 0x15U &&
                (saved_pstate & 0xFU) == 0U;

            if (guest_el0_svc) {
                const auto svc_number =
                    static_cast<std::uint16_t>(syndrome & 0xFFFFU);
                if (svc_number == SvcExitThread) {
                    std::uint32_t next_thread = 0U;
                    if (!terminate_current(next_thread, error)) return false;
                    report.stop_reason = cpu::StepResult::Halted;
                    report.instruction_budget_exhausted =
                        report.instructions_executed >= instruction_budget;
                    thread.last_step_result = cpu::StepResult::Halted;
                    return true;
                }

                bool handled = true;
                bool should_block = false;
                std::uint64_t blocked_wait_key = 0U;
                const auto decode_guest_handle = [](const std::uint64_t raw,
                    std::uint32_t& handle) {
                    if (raw > std::numeric_limits<std::uint32_t>::max())
                        return false;
                    handle = static_cast<std::uint32_t>(raw);
                    return true;
                };
                switch (svc_number) {
                case SvcGetProcessId:
                    thread.context.x[0] = thread.process_id;
                    break;
                case SvcGetThreadId:
                    thread.context.x[0] = thread.id;
                    break;
                case SvcGetCurrentProcessorNumber:
                    // This process runtime schedules one virtual CPU context.
                    thread.context.x[0] = 0U;
                    break;
                case SvcGetSystemTick:
                    // One virtual tick is retired for every executed guest instruction.
                    thread.context.x[0] = guest_tick_counter_;
                    break;
                case SvcYieldThread:
                    break;
                case SvcConnectToService: {
                    const std::uint64_t name_address = thread.context.x[0];
                    const std::uint64_t name_length = thread.context.x[1];
                    std::uint32_t session_handle = 0U;
                    std::string bridge_error;
                    bool connected = false;
                    if (ipc_bridge_ != nullptr && name_length > 0U &&
                        name_length <= 8U &&
                        memory.can_access(name_address,
                            static_cast<std::size_t>(name_length),
                            core::MemoryPermission::Read)) {
                        std::vector<std::uint8_t> name_bytes(
                            static_cast<std::size_t>(name_length));
                        if (memory.read(name_address, name_bytes, &bridge_error)) {
                            std::string service_name;
                            service_name.reserve(name_bytes.size());
                            for (const std::uint8_t byte : name_bytes)
                                service_name.push_back(static_cast<char>(byte));
                            connected = ipc_bridge_->connect(thread.process_id,
                                service_name, session_handle, &bridge_error);
                        }
                    }
                    thread.context.x[0] = connected ? session_handle : 0U;
                    thread.context.x[1] = connected ? 0U : 1U;
                    break;
                }
                case SvcSendSyncRequest: {
                    constexpr std::uint64_t MaximumGuestMessage =
                        static_cast<std::uint64_t>(
                            ipc::MaximumCmifPayloadSize) + 64U;
                    std::uint32_t session_handle = 0U;
                    const bool valid_session_handle =
                        decode_guest_handle(thread.context.x[0], session_handle);
                    const std::uint64_t request_address = thread.context.x[1];
                    const std::uint64_t request_size = thread.context.x[2];
                    const std::uint64_t response_address = thread.context.x[3];
                    const std::uint64_t response_capacity = thread.context.x[4];
                    std::uint64_t result_code = 1U;
                    std::uint64_t response_size = 0U;

                    if (valid_session_handle && ipc_bridge_ != nullptr &&
                        request_size > 0U && request_size <= MaximumGuestMessage &&
                        request_size <= static_cast<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max()) &&
                        response_capacity <= static_cast<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max())) {
                        std::vector<std::uint8_t> request(
                            static_cast<std::size_t>(request_size));
                        std::string bridge_error;
                        if (memory.read(request_address, request, &bridge_error)) {
                            std::vector<std::uint8_t> response;
                            if (ipc_bridge_->dispatch_message(thread.process_id,
                                    session_handle, request, response, &bridge_error)) {
                                if (response.size() >
                                    static_cast<std::size_t>(response_capacity)) {
                                    result_code = 3U;
                                } else if (!memory.write(response_address,
                                        std::span<const std::uint8_t>(
                                            response.data(), response.size()),
                                        &bridge_error)) {
                                    result_code = 2U;
                                } else {
                                    result_code = 0U;
                                    response_size = response.size();
                                }
                            }
                        } else {
                            result_code = 2U;
                        }
                    } else if (response_capacity >
                               static_cast<std::uint64_t>(
                                   std::numeric_limits<std::size_t>::max())) {
                        result_code = 2U;
                    }

                    thread.context.x[0] = result_code;
                    thread.context.x[1] = response_size;
                    break;
                }
                case SvcCreateProcess: {
                    const std::uint64_t image_address = thread.context.x[0];
                    const std::uint64_t image_size = thread.context.x[1];
                    const std::uint64_t stack_base = thread.context.x[2];
                    const std::uint64_t stack_size = thread.context.x[3];
                    const std::uint64_t name_address = thread.context.x[4];
                    const std::uint64_t name_length = thread.context.x[5];
                    const std::uint64_t raw_priority = thread.context.x[6];

                    std::uint32_t child_process_id = 0U;
                    std::uint32_t child_thread_id = 0U;
                    switch2::HomebrewElfLoadInfo loaded_image{};
                    std::string child_name;
                    std::vector<std::uint8_t> child_image;
                    bool prepared = false;

                    const bool valid_arguments =
                        image_size > 0U &&
                        image_size <= MaximumGuestProcessImageBytes &&
                        image_size <= static_cast<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max()) &&
                        stack_size > 0U &&
                        stack_size <= static_cast<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max()) &&
                        stack_base <= std::numeric_limits<std::uint64_t>::max() -
                            stack_size &&
                        name_length > 0U && name_length <= 64U &&
                        raw_priority <= 63U &&
                        memory.can_access(image_address,
                            static_cast<std::size_t>(image_size),
                            core::MemoryPermission::Read) &&
                        memory.can_access(name_address,
                            static_cast<std::size_t>(name_length),
                            core::MemoryPermission::Read);

                    if (valid_arguments) {
                        try {
                            child_image.resize(static_cast<std::size_t>(image_size));
                            std::vector<std::uint8_t> name_bytes(
                                static_cast<std::size_t>(name_length));
                            if (memory.read(image_address, child_image, nullptr) &&
                                memory.read(name_address, name_bytes, nullptr)) {
                                const bool printable_name =
                                    std::all_of(name_bytes.begin(), name_bytes.end(),
                                        [](const std::uint8_t value) {
                                            return value >= 0x21U && value <= 0x7EU;
                                        });
                                if (printable_name) {
                                    child_name.assign(name_bytes.begin(), name_bytes.end());
                                    prepared = true;
                                }
                            }
                        } catch (const std::bad_alloc&) {
                            prepared = false;
                        }
                    }

                    bool created = false;
                    if (prepared &&
                        create_process(child_name, child_process_id, nullptr) &&
                        load_process_elf(child_process_id, child_image,
                            stack_base, static_cast<std::size_t>(stack_size),
                            loaded_image, nullptr) &&
                        create_thread(child_process_id, loaded_image.entry_point,
                            stack_base + stack_size,
                            static_cast<std::uint8_t>(raw_priority), 0U,
                            child_thread_id, nullptr)) {
                        created = true;
                    }
                    if (!created && child_process_id != 0U)
                        (void)terminate_process(child_process_id, nullptr);

                    thread.context.x[0] = created ? child_process_id : 0U;
                    thread.context.x[1] = created ? child_thread_id : 0U;
                    thread.context.x[2] = created ? loaded_image.entry_point : 0U;
                    thread.context.x[3] = created ? 0U : 1U;
                    break;
                }
                case SvcCreateThread: {
                    const std::uint64_t entry_point = thread.context.x[0];
                    const std::uint64_t argument = thread.context.x[1];
                    const std::uint64_t stack_pointer = thread.context.x[2];
                    const std::uint64_t raw_priority = thread.context.x[3];
                    std::uint32_t new_thread_id = 0U;
                    const bool valid_guest_context =
                        raw_priority <= 63U &&
                        entry_point != 0U && (entry_point & 3U) == 0U &&
                        stack_pointer != 0U && (stack_pointer & 0xFULL) == 0U &&
                        memory.can_access(entry_point, 4U,
                            core::MemoryPermission::Execute) &&
                        memory.can_access(stack_pointer - 1U, 1U,
                            core::MemoryPermission::Write);
                    const bool created = valid_guest_context &&
                        create_thread(thread.process_id, entry_point,
                            stack_pointer, static_cast<std::uint8_t>(raw_priority),
                            argument, new_thread_id, nullptr);
                    thread.context.x[0] = created ? new_thread_id : 0U;
                    thread.context.x[1] = created ? 0U : 1U;
                    break;
                }
                case SvcCloseSession: {
                    std::string bridge_error;
                    std::uint32_t session_handle = 0U;
                    const bool closed =
                        decode_guest_handle(thread.context.x[0], session_handle) &&
                        ipc_bridge_ != nullptr &&
                        ipc_bridge_->close(thread.process_id, session_handle,
                            &bridge_error);
                    thread.context.x[0] = closed ? 0U : 1U;
                    break;
                }
                case SvcCreateEvent: {
                    std::uint32_t handle = 0U;
                    std::string sync_error;
                    const bool created = create_event(thread.process_id,
                        thread.context.x[0] != 0U,
                        thread.context.x[1] != 0U, handle, &sync_error);
                    thread.context.x[0] = created ? handle : 0U;
                    thread.context.x[1] = created ? 0U : 1U;
                    break;
                }
                case SvcSignalEvent: {
                    std::string sync_error;
                    std::uint32_t handle = 0U;
                    const bool signaled =
                        decode_guest_handle(thread.context.x[0], handle) &&
                        signal_event(thread.process_id, handle, &sync_error);
                    thread.context.x[0] = signaled ? 0U : 1U;
                    break;
                }
                case SvcClearEvent: {
                    std::string sync_error;
                    std::uint32_t handle = 0U;
                    const bool cleared =
                        decode_guest_handle(thread.context.x[0], handle) &&
                        clear_event(thread.process_id, handle, &sync_error);
                    thread.context.x[0] = cleared ? 0U : 1U;
                    break;
                }
                case SvcWaitEvent: {
                    std::uint32_t handle = 0U;
                    if (!decode_guest_handle(thread.context.x[0], handle)) {
                        thread.context.x[0] = 1U;
                        break;
                    }
                    bool signaled = false;
                    std::string sync_error;
                    if (!try_wait_event(thread.process_id, handle,
                                        signaled, &sync_error)) {
                        thread.context.x[0] = 1U;
                        break;
                    }
                    if (signaled) {
                        thread.context.x[0] = 0U;
                        break;
                    }
                    if (resolve_handle(thread.process_id, handle,
                            KernelObjectType::Event, blocked_wait_key)) {
                        should_block = true;
                    } else {
                        thread.context.x[0] = 1U;
                    }
                    break;
                }
                case SvcCreateSemaphore: {
                    std::uint32_t handle = 0U;
                    std::string sync_error;
                    const bool counts_fit =
                        thread.context.x[0] <=
                            std::numeric_limits<std::uint32_t>::max() &&
                        thread.context.x[1] <=
                            std::numeric_limits<std::uint32_t>::max();
                    const auto initial_count =
                        static_cast<std::uint32_t>(thread.context.x[0]);
                    const auto maximum_count =
                        static_cast<std::uint32_t>(thread.context.x[1]);
                    const bool created = counts_fit &&
                        create_semaphore(thread.process_id,
                            initial_count, maximum_count, handle, &sync_error);
                    thread.context.x[0] = created ? handle : 0U;
                    thread.context.x[1] = created ? 0U : 1U;
                    break;
                }
                case SvcReleaseSemaphore: {
                    std::uint32_t previous_count = 0U;
                    std::string sync_error;
                    std::uint32_t handle = 0U;
                    const bool released =
                        decode_guest_handle(thread.context.x[0], handle) &&
                        thread.context.x[1] <=
                            std::numeric_limits<std::uint32_t>::max() &&
                        release_semaphore(thread.process_id, handle,
                            static_cast<std::uint32_t>(thread.context.x[1]),
                            previous_count, &sync_error);
                    thread.context.x[0] = released ? previous_count : 0U;
                    thread.context.x[1] = released ? 0U : 1U;
                    break;
                }
                case SvcWaitSemaphore: {
                    std::uint32_t handle = 0U;
                    if (!decode_guest_handle(thread.context.x[0], handle)) {
                        thread.context.x[0] = 1U;
                        break;
                    }
                    bool acquired = false;
                    std::string sync_error;
                    if (!try_wait_semaphore(thread.process_id, handle,
                                            acquired, &sync_error)) {
                        thread.context.x[0] = 1U;
                        break;
                    }
                    if (acquired) {
                        thread.context.x[0] = 0U;
                        break;
                    }
                    if (resolve_handle(thread.process_id, handle,
                            KernelObjectType::Semaphore, blocked_wait_key)) {
                        should_block = true;
                    } else {
                        thread.context.x[0] = 1U;
                    }
                    break;
                }
                case SvcCreateMutex: {
                    std::uint32_t handle = 0U;
                    std::string sync_error;
                    const bool created = create_mutex(thread.process_id,
                        thread.context.x[0] != 0U, handle, &sync_error);
                    thread.context.x[0] = created ? handle : 0U;
                    thread.context.x[1] = created ? 0U : 1U;
                    break;
                }
                case SvcLockMutex: {
                    std::uint32_t handle = 0U;
                    if (!decode_guest_handle(thread.context.x[0], handle)) {
                        thread.context.x[0] = 1U;
                        break;
                    }
                    bool acquired = false;
                    std::string sync_error;
                    if (!try_lock_mutex(thread.process_id, handle, thread.id,
                                        acquired, &sync_error)) {
                        thread.context.x[0] = 1U;
                        break;
                    }
                    if (acquired) {
                        thread.context.x[0] = 0U;
                        break;
                    }
                    if (resolve_handle(thread.process_id, handle,
                            KernelObjectType::Mutex, blocked_wait_key)) {
                        should_block = true;
                    } else {
                        thread.context.x[0] = 1U;
                    }
                    break;
                }
                case SvcUnlockMutex: {
                    std::string sync_error;
                    std::uint32_t handle = 0U;
                    const bool unlocked =
                        decode_guest_handle(thread.context.x[0], handle) &&
                        unlock_mutex(thread.process_id, handle,
                            thread.id, &sync_error);
                    thread.context.x[0] = unlocked ? 0U : 1U;
                    break;
                }
                case SvcCloseSyncHandle: {
                    std::uint32_t handle = 0U;
                    std::uint64_t object_id = 0U;
                    bool is_sync_handle = false;
                    if (decode_guest_handle(thread.context.x[0], handle)) {
                        is_sync_handle =
                            resolve_handle(thread.process_id, handle,
                                KernelObjectType::Event, object_id) ||
                            resolve_handle(thread.process_id, handle,
                                KernelObjectType::Semaphore, object_id) ||
                            resolve_handle(thread.process_id, handle,
                                KernelObjectType::Mutex, object_id);
                    }
                    const bool closed = is_sync_handle &&
                        close_handle(thread.process_id, handle);
                    thread.context.x[0] = closed ? 0U : 1U;
                    break;
                }
                case SvcMapMemory:
                case SvcProtectMemory: {
                    const std::uint64_t base = thread.context.x[0];
                    const std::uint64_t size = thread.context.x[1];
                    const std::uint64_t raw_permissions = thread.context.x[2];
                    bool success = false;
                    std::string memory_error;
                    const bool valid_permissions = raw_permissions <= 7U &&
                        !((raw_permissions & 2U) != 0U &&
                          (raw_permissions & 4U) != 0U);
                    if (valid_permissions &&
                        size <= static_cast<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max())) {
                        const auto permissions =
                            static_cast<core::MemoryPermission>(raw_permissions);
                        if (svc_number == SvcMapMemory) {
                            success = map_process_region(thread.process_id,
                                base, static_cast<std::size_t>(size),
                                permissions, &memory_error);
                        } else {
                            success = protect_process_region(thread.process_id,
                                base, static_cast<std::size_t>(size),
                                permissions, &memory_error);
                        }
                    }
                    thread.context.x[0] = success ? 0U : 1U;
                    break;
                }
                case SvcUnmapMemory: {
                    const std::uint64_t base = thread.context.x[0];
                    const std::uint64_t size = thread.context.x[1];
                    std::string memory_error;
                    const bool success = size <= static_cast<std::uint64_t>(
                            std::numeric_limits<std::size_t>::max()) &&
                        unmap_process_region(thread.process_id, base,
                            static_cast<std::size_t>(size), &memory_error);
                    thread.context.x[0] = success ? 0U : 1U;
                    break;
                }
                default:
                    handled = false;
                    break;
                }

                if (handled) {
                    std::uint64_t return_address = 0U;
                    const arch::ExceptionRouter router;
                    if (!router.return_from_exception(registers, return_address)) {
                        thread.state = ThreadState::Faulted;
                        thread.wait_key = 0U;
                        current_thread_id_ = 0U;
                        release_owned_mutexes(thread.id);
                        report.stop_reason = cpu::StepResult::SystemRegisterFault;
                        thread.last_step_result = report.stop_reason;
                        report.instruction_budget_exhausted =
                            report.instructions_executed >= instruction_budget;
                        return true;
                    }
                    thread.context.restore_nzcv(saved_pstate);
                    thread.context.program_counter = return_address;
                    thread.last_step_result = cpu::StepResult::Executed;
                    report.stop_reason = cpu::StepResult::Executed;

                    if (should_block) {
                        if (blocked_wait_key == 0U || return_address < 4U) {
                            thread.state = ThreadState::Faulted;
                            thread.wait_key = 0U;
                            current_thread_id_ = 0U;
                            release_owned_mutexes(thread.id);
                            report.stop_reason = cpu::StepResult::SystemRegisterFault;
                            thread.last_step_result = report.stop_reason;
                            return true;
                        }
                        // Retry the blocking SVC after the wait object wakes
                        // this thread so it only reports successful acquisition
                        // after the event/semaphore/mutex is actually available.
                        thread.context.program_counter = return_address - 4U;
                        std::uint32_t next_thread = 0U;
                        if (!block_current(blocked_wait_key, next_thread, error))
                            return false;
                        report.stop_reason = cpu::StepResult::Branch;
                        report.instruction_budget_exhausted =
                            report.instructions_executed >= instruction_budget;
                        return true;
                    }

                    if (svc_number == SvcYieldThread) {
                        std::uint32_t next_thread = 0U;
                        if (!yield_current(next_thread, error)) return false;
                        if (next_thread != thread.id) {
                            report.stop_reason = cpu::StepResult::Branch;
                            report.instruction_budget_exhausted =
                                report.instructions_executed >= instruction_budget;
                            return true;
                        }
                    }
                    continue;
                }
                // Unknown SVCs are left at the selected EL1 vector. The guest
                // handler gets the opportunity to process them; none are
                // silently reported as successful.
            }
        }

        if (execution.stop_reason == cpu::StepResult::Halted) {
            thread.state = ThreadState::Terminated;
            thread.wait_key = 0U;
            if (current_thread_id_ == thread.id) current_thread_id_ = 0U;
            release_owned_mutexes(thread.id);
            break;
        }
        if (execution.stop_reason == cpu::StepResult::UnsupportedInstruction ||
            execution.stop_reason == cpu::StepResult::MemoryFault ||
            execution.stop_reason == cpu::StepResult::MisalignedProgramCounter ||
            execution.stop_reason == cpu::StepResult::SystemRegisterFault) {
            thread.state = ThreadState::Faulted;
            thread.wait_key = 0U;
            if (current_thread_id_ == thread.id) current_thread_id_ = 0U;
            release_owned_mutexes(thread.id);
            break;
        }
        if (execution.instructions_executed == 0U) break;
    }

    report.instruction_budget_exhausted =
        report.instructions_executed >= instruction_budget;
    return true;
}

bool Runtime::yield_current(
    std::uint32_t& next_thread_id, std::string* error) {
    if (current_thread_id_ == 0U) {
        set_error(error, "There is no running thread to yield.");
        return false;
    }
    return schedule_next(next_thread_id, error);
}

bool Runtime::block_current(
    const std::uint64_t wait_key, std::uint32_t& next_thread_id,
    std::string* error) {
    if (current_thread_id_ == 0U || wait_key == 0U) {
        set_error(error, "Blocking requires a running thread and a nonzero wait key.");
        return false;
    }
    auto current = threads_.find(current_thread_id_);
    if (current == threads_.end() ||
        current->second.state != ThreadState::Running) {
        set_error(error, "The scheduler current-thread state is inconsistent.");
        return false;
    }
    current->second.state = ThreadState::Blocked;
    current->second.wait_key = wait_key;
    current_thread_id_ = 0U;
    return dispatch_ready(next_thread_id);
}

bool Runtime::wake_one_waiter(const std::uint64_t wait_key,
                                std::uint32_t& awakened_thread_id) {
    awakened_thread_id = 0U;
    if (wait_key == 0U) return false;
    ThreadInfo* selected = nullptr;
    for (auto& [id, thread] : threads_) {
        (void)id;
        if (thread.state != ThreadState::Blocked || thread.wait_key != wait_key ||
            !process_is_active(thread.process_id))
            continue;
        if (selected == nullptr ||
            thread.priority < selected->priority ||
            (thread.priority == selected->priority &&
             thread.ready_order < selected->ready_order))
            selected = &thread;
    }
    if (selected == nullptr || !enqueue_ready(*selected, nullptr)) return false;
    awakened_thread_id = selected->id;
    return true;
}

std::size_t Runtime::wake_waiters(const std::uint64_t wait_key) {
    if (wait_key == 0U) return 0U;
    std::size_t awakened = 0U;
    for (auto& [id, thread] : threads_) {
        (void)id;
        if (thread.state != ThreadState::Blocked ||
            thread.wait_key != wait_key || !process_is_active(thread.process_id)) continue;
        if (!enqueue_ready(thread, nullptr)) break;
        ++awakened;
    }
    return awakened;
}

bool Runtime::terminate_current(
    std::uint32_t& next_thread_id, std::string* error) {
    if (current_thread_id_ == 0U) {
        set_error(error, "There is no running thread to terminate.");
        return false;
    }
    auto current = threads_.find(current_thread_id_);
    if (current == threads_.end() ||
        current->second.state != ThreadState::Running) {
        set_error(error, "The scheduler current-thread state is inconsistent.");
        return false;
    }
    current->second.state = ThreadState::Terminated;
    current->second.wait_key = 0U;
    const std::uint32_t terminated_thread_id = current->second.id;
    current_thread_id_ = 0U;
    release_owned_mutexes(terminated_thread_id);
    return dispatch_ready(next_thread_id);
}

bool Runtime::terminate_process(
    const std::uint32_t process_id, std::string* error) {
    auto process = processes_.find(process_id);
    if (process == processes_.end()) {
        set_error(error, "The process does not exist.");
        return false;
    }
    if (process->second.state == ProcessState::Terminated) return true;
    if (ipc_bridge_ != nullptr)
        (void)ipc_bridge_->close_process_sessions(process_id);
    process->second.state = ProcessState::Terminated;
    for (auto& [id, thread] : threads_) {
        (void)id;
        if (thread.process_id != process_id) continue;
        if (thread.id == current_thread_id_) current_thread_id_ = 0U;
        thread.state = ThreadState::Terminated;
        thread.wait_key = 0U;
    }
    for (const auto& [id, thread] : threads_) {
        if (thread.process_id == process_id) release_owned_mutexes(id);
    }
    for (auto handle = handles_.begin(); handle != handles_.end();) {
        if (handle->second.owner_process == process_id)
            handle = handles_.erase(handle);
        else
            ++handle;
    }
    prune_sync_objects();
    process_address_spaces_.erase(process_id);
    shared_execution_caches_.erase(process_id);
    process_execution_caches_.erase(process_id);
    return true;
}

bool Runtime::get_process(
    const std::uint32_t id, ProcessInfo& output) const {
    const auto found = processes_.find(id);
    if (found == processes_.end()) return false;
    output = found->second;
    return true;
}

bool Runtime::get_thread(
    const std::uint32_t id, ThreadInfo& output) const {
    const auto found = threads_.find(id);
    if (found == threads_.end()) return false;
    output = found->second;
    return true;
}

std::uint32_t Runtime::current_thread_id() const noexcept {
    return current_thread_id_;
}
std::size_t Runtime::process_count() const noexcept { return processes_.size(); }
std::size_t Runtime::thread_count() const noexcept { return threads_.size(); }

bool Runtime::map_process_region(const std::uint32_t process_id,
    const std::uint64_t base, const std::size_t size,
    const core::MemoryPermission permissions, std::string* error) {
    const auto space=process_address_spaces_.find(process_id);
    if(!process_is_active(process_id)||space==process_address_spaces_.end()){
        set_error(error,"The process has no active address space.");return false;
    }
    if(size==0U||size>MaximumProcessMemoryBytes-space->second.mapped_bytes){
        set_error(error,"The requested mapping exceeds the process memory budget.");return false;
    }
    if(!space->second.memory->map_region(base,size,error,permissions))return false;
    space->second.mapped_bytes+=size;
    return true;
}

bool Runtime::protect_process_region(const std::uint32_t process_id,
    const std::uint64_t base,const std::size_t size,
    const core::MemoryPermission permissions,std::string* error){
    const auto space=process_address_spaces_.find(process_id);
    if(!process_is_active(process_id)||space==process_address_spaces_.end()){
        set_error(error,"The process has no active address space.");return false;
    }
    return space->second.memory->protect_region(base,size,permissions,error);
}

bool Runtime::unmap_process_region(const std::uint32_t process_id,
    const std::uint64_t base,const std::size_t size,std::string* error){
    const auto space=process_address_spaces_.find(process_id);
    if(!process_is_active(process_id)||space==process_address_spaces_.end()){
        set_error(error,"The process has no active address space.");return false;
    }
    if(!space->second.memory->unmap_region(base,size,error))return false;
    space->second.mapped_bytes-=size;
    return true;
}

bool Runtime::read_process_memory(const std::uint32_t process_id,
    const std::uint64_t address,std::span<std::uint8_t> output,
    std::string* error) const{
    const auto space=process_address_spaces_.find(process_id);
    if(!process_is_active(process_id)||space==process_address_spaces_.end()){
        set_error(error,"The process has no active address space.");return false;
    }
    return space->second.memory->read(address,output,error);
}

bool Runtime::write_process_memory(const std::uint32_t process_id,
    const std::uint64_t address,std::span<const std::uint8_t> input,
    std::string* error){
    const auto space=process_address_spaces_.find(process_id);
    if(!process_is_active(process_id)||space==process_address_spaces_.end()){
        set_error(error,"The process has no active address space.");return false;
    }
    return space->second.memory->write(address,input,error);
}

std::size_t Runtime::process_memory_bytes(const std::uint32_t process_id) const noexcept{
    const auto space=process_address_spaces_.find(process_id);
    return space==process_address_spaces_.end()?0U:space->second.mapped_bytes;
}

bool Runtime::load_process_elf(const std::uint32_t process_id,
    const std::span<const std::uint8_t> image,const std::uint64_t stack_base,
    const std::size_t stack_size,switch2::HomebrewElfLoadInfo& info,
    std::string* error){
    info={};
    const auto space=process_address_spaces_.find(process_id);
    if(!process_is_active(process_id)||space==process_address_spaces_.end()||
       space->second.memory==nullptr){
        set_error(error,"The target process does not have an active address space.");
        return false;
    }
    if(stack_size==0U||(stack_base&0xFFFU)!=0U||(stack_size&0xFFFU)!=0U||
       stack_size>MaximumProcessMemoryBytes||
       space->second.mapped_bytes>MaximumProcessMemoryBytes-stack_size){
        set_error(error,"The requested process stack is invalid or exceeds the process memory budget.");
        return false;
    }
    const std::size_t image_budget=MaximumProcessMemoryBytes-
        space->second.mapped_bytes-stack_size;
    if(!space->second.memory->map_region(stack_base,stack_size,error,
            core::MemoryPermission::ReadWrite))return false;

    switch2::HomebrewElfLoader loader;
    switch2::HomebrewElfLoadInfo candidate{};
    if(!loader.load(image,*space->second.memory,candidate,error,
            static_cast<std::uint64_t>(image_budget))){
        (void)space->second.memory->unmap_region(stack_base,stack_size);
        return false;
    }
    if(candidate.total_memory_bytes>
       MaximumProcessMemoryBytes-space->second.mapped_bytes-stack_size){
        (void)space->second.memory->unmap_region(stack_base,stack_size);
        set_error(error,"ELF image and process stack exceed the process memory budget.");
        return false;
    }
    space->second.mapped_bytes+=stack_size+
        static_cast<std::size_t>(candidate.total_memory_bytes);
    info=candidate;
    return true;
}




bool Runtime::load_process_nro(const std::uint32_t process_id,
    const std::span<const std::uint8_t> image,
    const std::uint64_t image_base, const std::uint64_t stack_base,
    const std::size_t stack_size, switchfmt::NroLoadInfo& info,
    std::string* error) {
    info = {};
    const auto space = process_address_spaces_.find(process_id);
    if (!process_is_active(process_id) ||
        space == process_address_spaces_.end() || space->second.memory == nullptr) {
        set_error(error, "The target process does not have an active address space.");
        return false;
    }
    if (stack_size == 0U || (stack_base & 0xFFFU) != 0U ||
        (stack_size & 0xFFFU) != 0U ||
        stack_size > MaximumProcessMemoryBytes ||
        space->second.mapped_bytes > MaximumProcessMemoryBytes - stack_size ||
        stack_base > std::numeric_limits<std::uint64_t>::max() - stack_size) {
        set_error(error, "The requested NRO process stack is invalid or exceeds the process memory budget.");
        return false;
    }

    if (!space->second.memory->map_region(stack_base, stack_size, error,
            core::MemoryPermission::ReadWrite)) return false;

    switchfmt::NroLoadInfo candidate{};
    if (!switchfmt::load_restricted_nro_memory_image(image,
            *space->second.memory, image_base, candidate, error)) {
        (void)space->second.memory->unmap_region(stack_base, stack_size);
        return false;
    }
    if (candidate.image_memory_bytes >
        MaximumProcessMemoryBytes - space->second.mapped_bytes - stack_size) {
        (void)switchfmt::unload_restricted_nro_memory_image(
            *space->second.memory, candidate);
        (void)space->second.memory->unmap_region(stack_base, stack_size);
        set_error(error, "NRO image and stack exceed the process memory budget.");
        return false;
    }

    candidate.stack_address = stack_base;
    candidate.stack_size = stack_size;
    candidate.stack_pointer = stack_base + stack_size;
    space->second.mapped_bytes += stack_size +
        static_cast<std::size_t>(candidate.image_memory_bytes);
    info = candidate;
    return true;
}


bool Runtime::load_process_nso(const std::uint32_t process_id,
    const std::span<const std::uint8_t> image,
    const std::uint64_t image_base, const std::uint64_t entry_offset,
    const std::uint64_t stack_base, const std::size_t stack_size,
    switchfmt::NsoLoadInfo& info, std::string* error) {
    info = {};
    const auto space = process_address_spaces_.find(process_id);
    if (!process_is_active(process_id) ||
        space == process_address_spaces_.end() || space->second.memory == nullptr) {
        set_error(error, "The target process does not have an active address space.");
        return false;
    }
    if (stack_size == 0U || (stack_base & 0xFFFU) != 0U ||
        (stack_size & 0xFFFU) != 0U ||
        stack_size > MaximumProcessMemoryBytes ||
        space->second.mapped_bytes > MaximumProcessMemoryBytes - stack_size ||
        stack_base > std::numeric_limits<std::uint64_t>::max() - stack_size) {
        set_error(error, "The requested NSO process stack is invalid or exceeds the process memory budget.");
        return false;
    }

    if (!space->second.memory->map_region(stack_base, stack_size, error,
            core::MemoryPermission::ReadWrite)) return false;

    switchfmt::NsoLoader loader;
    switchfmt::NsoLoadInfo candidate{};
    if (!loader.load(image, *space->second.memory, image_base,
                     entry_offset, candidate, error)) {
        (void)space->second.memory->unmap_region(stack_base, stack_size);
        return false;
    }
    if (candidate.image_memory_bytes >
        MaximumProcessMemoryBytes - space->second.mapped_bytes - stack_size) {
        (void)loader.unload(*space->second.memory, candidate);
        (void)space->second.memory->unmap_region(stack_base, stack_size);
        set_error(error, "NSO image and stack exceed the process memory budget.");
        return false;
    }

    candidate.stack_address = stack_base;
    candidate.stack_size = stack_size;
    candidate.stack_pointer = stack_base + stack_size;
    space->second.mapped_bytes += stack_size +
        static_cast<std::size_t>(candidate.image_memory_bytes);
    info = candidate;
    return true;
}


bool Runtime::run_current(const std::uint64_t instruction_budget,
    ThreadRunReport& report, std::string* error) {
    report = {};
    if (current_thread_id_ == 0U || instruction_budget == 0U) {
        set_error(error, "Running a guest thread requires a scheduled thread and nonzero instruction budget.");
        return false;
    }
    const auto thread = threads_.find(current_thread_id_);
    if (thread == threads_.end() || thread->second.state != ThreadState::Running ||
        !process_is_active(thread->second.process_id)) {
        set_error(error, "The current guest-thread state is invalid.");
        return false;
    }
    const auto space = process_address_spaces_.find(thread->second.process_id);
    if (space == process_address_spaces_.end() || space->second.memory == nullptr) {
        set_error(error, "The current process has no address space.");
        return false;
    }
    return run_thread_with_services(thread->second, *space->second.memory,
        process_execution_caches_[thread->second.process_id],
        instruction_budget, report, error);
}

bool Runtime::create_handle(
    const std::uint32_t owner_process, const KernelObjectType type,
    const std::uint64_t object_id, std::uint32_t& handle,
    std::string* error) {
    if (!process_is_active(owner_process)) {
        set_error(error, "Kernel handles can only be created for an active process.");
        return false;
    }
    if (object_id == 0U) {
        set_error(error, "Kernel object identifiers must be nonzero.");
        return false;
    }
    if (handles_.size() >= MaximumHandles ||
        next_handle_ == std::numeric_limits<std::uint32_t>::max()) {
        set_error(error, "The bounded kernel handle table is full.");
        return false;
    }
    HandleInfo info{};
    info.value = next_handle_++;
    info.owner_process = owner_process;
    info.type = type;
    info.object_id = object_id;
    handle = info.value;
    handles_.emplace(info.value, info);
    return true;
}

bool Runtime::resolve_handle(
    const std::uint32_t owner_process, const std::uint32_t handle,
    const KernelObjectType expected_type, std::uint64_t& object_id) const {
    const auto found = handles_.find(handle);
    if (found == handles_.end() ||
        found->second.owner_process != owner_process ||
        found->second.type != expected_type ||
        !process_is_active(owner_process)) return false;
    object_id = found->second.object_id;
    return true;
}

bool Runtime::close_handle(
    const std::uint32_t owner_process, const std::uint32_t handle) {
    const auto found = handles_.find(handle);
    if (found == handles_.end() ||
        found->second.owner_process != owner_process) return false;
    handles_.erase(found);
    prune_sync_objects();
    return true;
}

std::size_t Runtime::handle_count() const noexcept { return handles_.size(); }

std::uint64_t Runtime::allocate_sync_object_id() noexcept {
    const std::uint64_t result = next_sync_object_id_;
    if (next_sync_object_id_ != std::numeric_limits<std::uint64_t>::max())
        ++next_sync_object_id_;
    else
        next_sync_object_id_ = 0U;
    return result;
}

Runtime::SyncObject* Runtime::find_sync_object(
    const std::uint32_t owner_process, const std::uint32_t handle,
    const KernelObjectType expected_type, std::uint64_t& object_id) noexcept {
    if (!resolve_handle(owner_process, handle, expected_type, object_id))
        return nullptr;
    const auto found = sync_objects_.find(object_id);
    return found == sync_objects_.end() ? nullptr : &found->second;
}

void Runtime::release_owned_mutexes(const std::uint32_t thread_id) noexcept {
    for (auto& [object_id, object] : sync_objects_) {
        if (object.type != KernelObjectType::Mutex ||
            object.owner_thread != thread_id) continue;
        object.owner_thread = 0U;
        object.recursion_depth = 0U;
        std::uint32_t awakened = 0U;
        (void)wake_one_waiter(object_id, awakened);
    }
}

void Runtime::prune_sync_objects() noexcept {
    for (auto object = sync_objects_.begin(); object != sync_objects_.end();) {
        const bool referenced = std::any_of(handles_.begin(), handles_.end(),
            [&object](const auto& entry) {
                return entry.second.object_id == object->first;
            });
        if (!referenced) object = sync_objects_.erase(object);
        else ++object;
    }
}

bool Runtime::create_event(const std::uint32_t owner_process,
    const bool initially_signaled, const bool auto_reset,
    std::uint32_t& handle, std::string* error) {
    if (!process_is_active(owner_process) ||
        sync_objects_.size() >= MaximumHandles || next_sync_object_id_ == 0U) {
        set_error(error, "An event requires an active owner and available kernel-object capacity.");
        return false;
    }
    const std::uint64_t object_id = allocate_sync_object_id();
    SyncObject object{};
    object.type = KernelObjectType::Event;
    object.signaled = initially_signaled;
    object.auto_reset = auto_reset;
    sync_objects_.emplace(object_id, object);
    if (!create_handle(owner_process, KernelObjectType::Event, object_id, handle, error)) {
        sync_objects_.erase(object_id);
        return false;
    }
    return true;
}

bool Runtime::signal_event(const std::uint32_t owner_process,
    const std::uint32_t handle, std::string* error) {
    std::uint64_t object_id = 0U;
    SyncObject* object = find_sync_object(owner_process, handle,
                                          KernelObjectType::Event, object_id);
    if (object == nullptr) {
        set_error(error, "The event handle is invalid or does not reference a live event.");
        return false;
    }
    object->signaled = true;
    if (object->auto_reset) {
        // The awakened guest waiter retries its SVC and consumes the signal
        // through try_wait_event; do not consume it while merely waking it.
        std::uint32_t awakened = 0U;
        (void)wake_one_waiter(object_id, awakened);
    } else {
        (void)wake_waiters(object_id);
    }
    return true;
}

bool Runtime::clear_event(const std::uint32_t owner_process,
    const std::uint32_t handle, std::string* error) {
    std::uint64_t object_id = 0U;
    SyncObject* object = find_sync_object(owner_process, handle,
                                          KernelObjectType::Event, object_id);
    if (object == nullptr) {
        set_error(error, "The event handle is invalid or does not reference a live event.");
        return false;
    }
    object->signaled = false;
    return true;
}

bool Runtime::try_wait_event(const std::uint32_t owner_process,
    const std::uint32_t handle, bool& signaled, std::string* error) {
    signaled = false;
    std::uint64_t object_id = 0U;
    SyncObject* object = find_sync_object(owner_process, handle,
                                          KernelObjectType::Event, object_id);
    if (object == nullptr) {
        set_error(error, "The event handle is invalid or does not reference a live event.");
        return false;
    }
    signaled = object->signaled;
    if (signaled && object->auto_reset) object->signaled = false;
    return true;
}

bool Runtime::create_semaphore(const std::uint32_t owner_process,
    const std::uint32_t initial_count, const std::uint32_t maximum_count,
    std::uint32_t& handle, std::string* error) {
    if (!process_is_active(owner_process) || maximum_count == 0U ||
        initial_count > maximum_count || sync_objects_.size() >= MaximumHandles ||
        next_sync_object_id_ == 0U) {
        set_error(error, "Semaphore counts or owner are invalid, or kernel-object capacity is exhausted.");
        return false;
    }
    const std::uint64_t object_id = allocate_sync_object_id();
    SyncObject object{};
    object.type = KernelObjectType::Semaphore;
    object.count = initial_count;
    object.maximum_count = maximum_count;
    sync_objects_.emplace(object_id, object);
    if (!create_handle(owner_process, KernelObjectType::Semaphore, object_id,
                       handle, error)) {
        sync_objects_.erase(object_id);
        return false;
    }
    return true;
}

bool Runtime::release_semaphore(const std::uint32_t owner_process,
    const std::uint32_t handle, const std::uint32_t release_count,
    std::uint32_t& previous_count, std::string* error) {
    std::uint64_t object_id = 0U;
    SyncObject* object = find_sync_object(owner_process, handle,
                                          KernelObjectType::Semaphore, object_id);
    if (object == nullptr || release_count == 0U) {
        set_error(error, "The semaphore handle or release count is invalid.");
        return false;
    }
    if (release_count > object->maximum_count - object->count) {
        set_error(error, "Releasing would exceed the semaphore maximum count.");
        return false;
    }
    previous_count = object->count;
    object->count += release_count;
    (void)wake_waiters(object_id);
    return true;
}

bool Runtime::try_wait_semaphore(const std::uint32_t owner_process,
    const std::uint32_t handle, bool& acquired, std::string* error) {
    acquired = false;
    std::uint64_t object_id = 0U;
    SyncObject* object = find_sync_object(owner_process, handle,
                                          KernelObjectType::Semaphore, object_id);
    if (object == nullptr) {
        set_error(error, "The semaphore handle is invalid or does not reference a live semaphore.");
        return false;
    }
    if (object->count != 0U) {
        --object->count;
        acquired = true;
    }
    return true;
}

bool Runtime::create_mutex(const std::uint32_t owner_process,
    const bool recursive, std::uint32_t& handle, std::string* error) {
    if (!process_is_active(owner_process) || sync_objects_.size() >= MaximumHandles ||
        next_sync_object_id_ == 0U) {
        set_error(error, "A mutex requires an active owner and available kernel-object capacity.");
        return false;
    }
    const std::uint64_t object_id = allocate_sync_object_id();
    SyncObject object{};
    object.type = KernelObjectType::Mutex;
    object.recursive = recursive;
    sync_objects_.emplace(object_id, object);
    if (!create_handle(owner_process, KernelObjectType::Mutex, object_id, handle, error)) {
        sync_objects_.erase(object_id);
        return false;
    }
    return true;
}

bool Runtime::try_lock_mutex(const std::uint32_t owner_process,
    const std::uint32_t handle, const std::uint32_t thread_id,
    bool& acquired, std::string* error) {
    acquired = false;
    std::uint64_t object_id = 0U;
    SyncObject* object = find_sync_object(owner_process, handle,
                                          KernelObjectType::Mutex, object_id);
    const auto thread = threads_.find(thread_id);
    if (object == nullptr || thread == threads_.end() ||
        thread->second.process_id != owner_process ||
        thread->second.state == ThreadState::Terminated) {
        set_error(error, "Mutex handle or owning thread is invalid.");
        return false;
    }
    if (object->owner_thread == 0U) {
        object->owner_thread = thread_id;
        object->recursion_depth = 1U;
        acquired = true;
    } else if (object->owner_thread == thread_id && object->recursive &&
               object->recursion_depth < std::numeric_limits<std::uint32_t>::max()) {
        ++object->recursion_depth;
        acquired = true;
    }
    return true;
}

bool Runtime::unlock_mutex(const std::uint32_t owner_process,
    const std::uint32_t handle, const std::uint32_t thread_id,
    std::string* error) {
    std::uint64_t object_id = 0U;
    SyncObject* object = find_sync_object(owner_process, handle,
                                          KernelObjectType::Mutex, object_id);
    if (object == nullptr || object->owner_thread != thread_id ||
        object->recursion_depth == 0U) {
        set_error(error, "Only the owning thread can unlock this mutex.");
        return false;
    }
    --object->recursion_depth;
    if (object->recursion_depth == 0U) {
        object->owner_thread = 0U;
        std::uint32_t awakened = 0U;
        (void)wake_one_waiter(object_id, awakened);
    }
    return true;
}

} // namespace lucid::kernel
