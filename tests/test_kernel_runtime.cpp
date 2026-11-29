#include "lucid/kernel/runtime.hpp"

#include <array>

#include <cstdint>
#include <iostream>
#include <string>
#include <vector>

namespace {
int failures = 0;
void expect(const bool condition, const char* message) {
    if (condition) std::cout << "[PASS] " << message << "\n";
    else { ++failures; std::cerr << "[FAIL] " << message << "\n"; }
}

void put_elf16(std::vector<std::uint8_t>& bytes,const std::size_t offset,
                 const std::uint16_t value){
    bytes[offset]=static_cast<std::uint8_t>(value&0xFFU);
    bytes[offset+1U]=static_cast<std::uint8_t>(value>>8U);
}
void put_elf32(std::vector<std::uint8_t>& bytes,const std::size_t offset,
               const std::uint32_t value){
    for(std::size_t i=0U;i<4U;++i)
        bytes[offset+i]=static_cast<std::uint8_t>((value>>(i*8U))&0xFFU);
}
void put_elf64(std::vector<std::uint8_t>& bytes,const std::size_t offset,
               const std::uint64_t value){
    for(std::size_t i=0U;i<8U;++i)
        bytes[offset+i]=static_cast<std::uint8_t>((value>>(i*8U))&0xFFU);
}
std::vector<std::uint8_t> make_static_a64_elf(){
    std::vector<std::uint8_t> bytes(0x104U,0U);
    bytes[0]=0x7FU;bytes[1]='E';bytes[2]='L';bytes[3]='F';
    bytes[4]=2U;bytes[5]=1U;bytes[6]=1U;
    put_elf16(bytes,16U,2U);put_elf16(bytes,18U,183U);
    put_elf32(bytes,20U,1U);put_elf64(bytes,24U,0x100000U);
    put_elf64(bytes,32U,64U);
    put_elf16(bytes,52U,64U);put_elf16(bytes,54U,56U);
    put_elf16(bytes,56U,1U);
    put_elf32(bytes,64U,1U);put_elf32(bytes,68U,5U);
    put_elf64(bytes,72U,0x100U);
    put_elf64(bytes,80U,0x100000U);put_elf64(bytes,88U,0x100000U);
    put_elf64(bytes,96U,4U);put_elf64(bytes,104U,16U);
    put_elf64(bytes,112U,0x100U);
    bytes[0x100U]=0x1FU;bytes[0x101U]=0x20U;
    bytes[0x102U]=0x03U;bytes[0x103U]=0xD5U; // NOP
    return bytes;
}

void test_process_and_thread_creation() {
    lucid::kernel::Runtime runtime;
    std::uint32_t process = 0U, invalid = 0U;
    std::string error;
    expect(!runtime.create_process("", invalid, &error), "reject an empty process name");
    expect(runtime.create_process("homebrew-test", process, &error),
           "create an active guest process");
    expect(process != 0U && runtime.process_count() == 1U,
           "assign a stable nonzero process identifier");
    std::uint32_t thread = 0U;
    expect(!runtime.create_thread(process, 0x1001U, 0x8000U, 10U, 0U, thread, &error),
           "reject an unaligned thread entry point");
    expect(!runtime.create_thread(process, 0x1000U, 0x8008U, 10U, 0U, thread, &error),
           "reject a misaligned thread stack pointer");
    expect(runtime.create_thread(process, 0x1000U, 0x8000U, 10U, 42U, thread, &error),
           "create a ready guest thread");
    lucid::kernel::ThreadInfo info{};
    expect(runtime.get_thread(thread, info) &&
           info.state == lucid::kernel::ThreadState::Ready &&
           info.context.program_counter == 0x1000U &&
           info.context.sp == 0x8000U && info.context.x[0] == 42U,
           "initialize entry PC, aligned SP and argument register X0");
}

void test_priority_scheduling_and_waits() {
    lucid::kernel::Runtime runtime;
    std::uint32_t process_a = 0U, process_b = 0U;
    std::uint32_t low = 0U, middle = 0U, high_a = 0U, high_b = 0U;
    std::string error;
    expect(runtime.create_process("process-a", process_a, &error) &&
           runtime.create_process("process-b", process_b, &error),
           "create two independent guest processes");
    expect(runtime.create_thread(process_a, 0x1000U, 0x8000U, 20U, 0U, low, &error) &&
           runtime.create_thread(process_a, 0x2000U, 0x9000U, 10U, 0U, middle, &error) &&
           runtime.create_thread(process_b, 0x3000U, 0xA000U, 1U, 0U, high_a, &error) &&
           runtime.create_thread(process_b, 0x4000U, 0xB000U, 1U, 0U, high_b, &error),
           "create threads at three scheduler priorities");

    std::uint32_t scheduled = 0U;
    expect(runtime.schedule_next(scheduled, &error) && scheduled == high_a,
           "dispatch the highest-priority ready thread first");
    expect(runtime.yield_current(scheduled, &error) && scheduled == high_b,
           "yield fairly between equal-priority ready threads");
    expect(runtime.block_current(0x55U, scheduled, &error) && scheduled == high_a,
           "block current thread and dispatch its equal-priority peer");
    expect(runtime.wake_waiters(0x55U) == 1U,
           "wake exactly the thread waiting on a matching wait key");
    expect(runtime.block_current(0x66U, scheduled, &error) && scheduled == high_b,
           "return to the other ready high-priority thread");
    expect(runtime.block_current(0x55U, scheduled, &error) && scheduled == middle,
           "block the second high-priority thread and dispatch the next priority");
    expect(runtime.wake_waiters(0x55U) == 1U,
           "wake a blocked thread back into the ready set");
    expect(runtime.yield_current(scheduled, &error) && scheduled == high_b,
           "select the newly woken higher-priority thread");
    expect(runtime.terminate_process(process_b, &error),
           "terminate a process with runnable and blocked threads");
    expect(runtime.schedule_next(scheduled, &error) && scheduled == middle,
           "dispatch the remaining process after terminating its peer");
    lucid::kernel::ThreadInfo info{};
    expect(runtime.get_thread(middle, info) &&
           info.state == lucid::kernel::ThreadState::Running,
           "track the dispatched thread state");
}

void test_process_owned_handles() {
    lucid::kernel::Runtime runtime;
    std::uint32_t process_a = 0U, process_b = 0U;
    std::string error;
    expect(runtime.create_process("owner", process_a, &error) &&
           runtime.create_process("other", process_b, &error),
           "create processes for handle-isolation tests");
    std::uint32_t handle = 0U;
    expect(runtime.create_handle(process_a, lucid::kernel::KernelObjectType::Event,
                                 0xABCDEFU, handle, &error),
           "allocate a process-owned event handle");
    std::uint64_t object_id = 0U;
    expect(runtime.resolve_handle(process_a, handle,
                                  lucid::kernel::KernelObjectType::Event, object_id) &&
           object_id == 0xABCDEFU,
           "resolve a handle for its owner and required type");
    expect(!runtime.resolve_handle(process_b, handle,
                                   lucid::kernel::KernelObjectType::Event, object_id),
           "prevent another process from resolving the handle");
    expect(!runtime.resolve_handle(process_a, handle,
                                   lucid::kernel::KernelObjectType::Mutex, object_id),
           "reject resolving a handle as the wrong object type");
    expect(runtime.close_handle(process_a, handle) &&
           !runtime.resolve_handle(process_a, handle,
                                   lucid::kernel::KernelObjectType::Event, object_id),
           "close and invalidate a process-owned handle");
    expect(runtime.create_handle(process_a, lucid::kernel::KernelObjectType::Session,
                                 0x1234U, handle, &error),
           "create a handle for process cleanup testing");
    expect(runtime.handle_count() == 1U, "count active process handles");
    expect(runtime.terminate_process(process_a, &error),
           "terminate a guest process");
    lucid::kernel::ProcessInfo info{};
    expect(runtime.get_process(process_a, info) &&
           info.state == lucid::kernel::ProcessState::Terminated,
           "record process termination");
    expect(runtime.handle_count() == 0U,
           "close all process-owned handles during termination");
    expect(!runtime.resolve_handle(process_a, handle,
                                   lucid::kernel::KernelObjectType::Session, object_id),
           "prevent handle use after owner process termination");
    expect(!runtime.create_thread(process_a, 0x5000U, 0xC000U, 5U, 0U,
                                  handle, &error),
           "prevent thread creation in a terminated process");
}
void test_static_elf_loads_into_private_process_and_runs() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::uint32_t process=0U,thread=0U,scheduled=0U;
    std::string error;
    expect(runtime.create_process("static-elf-process",process,&error),
        "create process for integrated static ELF loader test");
    const auto image=make_static_a64_elf();
    constexpr std::uint64_t stack_base=0x0000F00000000000ULL;
    constexpr std::size_t stack_size=64U*1024U;
    switch2::HomebrewElfLoadInfo info{};
    expect(runtime.load_process_elf(process,image,stack_base,stack_size,info,&error),
        "load an AArch64 static ELF and stack into the process-owned memory map");
    expect(info.entry_point==0x100000U&&info.loaded_segments==1U&&
           info.total_memory_bytes==16U,
        "report loaded ELF entry and process segment memory");
    expect(runtime.process_memory_bytes(process)==stack_size+16U,
        "account both ELF segments and the process stack against its memory budget");
    std::array<std::uint8_t,16U> code_and_bss{};
    expect(runtime.read_process_memory(process,info.entry_point,code_and_bss,&error)&&
           code_and_bss[0]==0x1FU&&code_and_bss[1]==0x20U&&
           code_and_bss[2]==0x03U&&code_and_bss[3]==0xD5U&&
           code_and_bss[15]==0U,
        "verify ELF code bytes and zero-filled BSS in the process address space");
    std::uint32_t stack_thread=0U;
    expect(runtime.create_thread(process,info.entry_point,stack_base+stack_size,
        8U,0U,stack_thread,&error)&&
        runtime.schedule_next(scheduled,&error)&&scheduled==stack_thread,
        "create and schedule the process main thread at the ELF entry point");
    kernel::ThreadRunReport report{};
    expect(runtime.run_current(1U,report,&error)&&
           report.instructions_executed==1U&&report.instruction_budget_exhausted,
        "execute the ELF entry instruction through the process-local A64 block cache");
    kernel::ThreadInfo thread_info{};
    expect(runtime.get_thread(stack_thread,thread_info)&&
           thread_info.state==kernel::ThreadState::Running&&
           thread_info.context.program_counter==info.entry_point+4U,
        "preserve the ELF thread CPU context after its first instruction");
    expect(!runtime.write_process_memory(process,info.entry_point,
        std::span<const std::uint8_t>(code_and_bss.data(),1U),&error),
        "keep ELF executable text read-only after process loading");
    expect(runtime.terminate_process(process,&error)&&
           runtime.process_memory_bytes(process)==0U,
        "release process ELF and stack mappings on process exit");

    kernel::Runtime rejected_runtime;
    std::uint32_t rejected_process=0U;
    expect(rejected_runtime.create_process("rejected-elf",rejected_process,&error),
        "create process for invalid ELF rollback test");
    auto truncated=image;
    truncated.resize(80U);
    switch2::HomebrewElfLoadInfo rejected_info{};
    expect(!rejected_runtime.load_process_elf(rejected_process,truncated,
        stack_base,stack_size,rejected_info,&error),
        "reject a truncated process ELF before executable launch");
    expect(rejected_runtime.process_memory_bytes(rejected_process)==0U,
        "roll back the reserved process stack after ELF load rejection");
}

void test_process_address_space_isolation_and_execution() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process_a=0U,process_b=0U,thread_a=0U,thread_b=0U,scheduled=0U;
    expect(runtime.create_process("isolated-a",process_a,&error)&&
           runtime.create_process("isolated-b",process_b,&error),
        "create two isolated guest processes");
    expect(runtime.map_process_region(process_a,0x1000U,0x1000U,
        core::MemoryPermission::ReadWriteExecute,&error)&&
           runtime.map_process_region(process_b,0x1000U,0x1000U,
        core::MemoryPermission::ReadWriteExecute,&error),
        "map the same virtual address independently in both processes");
    const std::array<std::uint32_t,3U> code_a{0xD2800540U,0x91002000U,0x14000000U};
    const std::array<std::uint32_t,2U> code_b{0xD2800120U,0x14000000U};
    std::array<std::uint8_t,12U> bytes_a{};
    std::array<std::uint8_t,8U> bytes_b{};
    for(std::size_t i=0U;i<code_a.size();++i)
        for(std::size_t b=0U;b<4U;++b)
            bytes_a[i*4U+b]=static_cast<std::uint8_t>((code_a[i]>>(b*8U))&0xFFU);
    for(std::size_t i=0U;i<code_b.size();++i)
        for(std::size_t b=0U;b<4U;++b)
            bytes_b[i*4U+b]=static_cast<std::uint8_t>((code_b[i]>>(b*8U))&0xFFU);
    expect(runtime.write_process_memory(process_a,0x1000U,bytes_a,&error)&&
           runtime.write_process_memory(process_b,0x1000U,bytes_b,&error),
        "write different code into matching virtual addresses in each process");
    std::array<std::uint8_t,12U> read_a{};
    expect(runtime.read_process_memory(process_a,0x1000U,read_a,&error)&&
           read_a==bytes_a,"read process A code from its own memory map");
    std::array<std::uint8_t,12U> read_b{};
    expect(runtime.read_process_memory(process_b,0x1000U,read_b,&error)&&
           read_b[0]==bytes_b[0]&&read_b[4]==bytes_b[4],
        "read process B code from its independent memory map");
    expect(runtime.create_thread(process_a,0x1000U,0x8000U,5U,0U,thread_a,&error)&&
           runtime.create_thread(process_b,0x1000U,0x9000U,10U,0U,thread_b,&error),
        "create threads owned by each isolated process");
    expect(runtime.schedule_next(scheduled,&error)&&scheduled==thread_a,
        "dispatch process A thread first");
    kernel::ThreadRunReport report{};
    expect(runtime.run_current(2U,report,&error)&&report.instructions_executed==2U,
        "execute process A thread from its private address space");
    kernel::ThreadInfo info_a{},info_b{};
    expect(runtime.get_thread(thread_a,info_a)&&info_a.context.x[0]==50U,
        "process A thread receives only its own instruction results");
    expect(runtime.block_current(0xAAU,scheduled,&error)&&scheduled==thread_b,
        "block process A and dispatch process B");
    expect(runtime.run_current(2U,report,&error)&&report.instructions_executed==2U,
        "execute process B thread using the same virtual PC in another address space");
    expect(runtime.get_thread(thread_b,info_b)&&info_b.context.x[0]==9U,
        "process B executes its independent instruction bytes");
    expect(runtime.get_thread(thread_a,info_a)&&info_a.context.x[0]==50U,
        "process B execution does not overwrite process A CPU state");
    expect(runtime.process_memory_bytes(process_a)==0x1000U&&
           runtime.process_memory_bytes(process_b)==0x1000U,
        "track per-process mapped memory usage");
    expect(!runtime.map_process_region(process_a,0x5000U,
        kernel::MaximumProcessMemoryBytes+1U,core::MemoryPermission::ReadWrite,&error)&&
        runtime.process_memory_bytes(process_a)==0x1000U,
        "reject a process mapping that exceeds its 512 MiB memory budget");
    expect(runtime.protect_process_region(process_b,0x1000U,0x1000U,
        core::MemoryPermission::Read|core::MemoryPermission::Execute,&error),
        "apply process-local executable read-only permissions");
    expect(!runtime.write_process_memory(process_b,0x1000U,bytes_b,&error),
        "reject writes after a process memory region becomes read-only");
    expect(runtime.terminate_process(process_b,&error),
        "terminate a process and release its private address space");
    expect(!runtime.read_process_memory(process_b,0x1000U,read_b,&error)&&
           runtime.process_memory_bytes(process_b)==0U,
        "prevent access to memory after process termination");
    expect(runtime.read_process_memory(process_a,0x1000U,read_a,&error)&&
           read_a==bytes_a,"preserve process A memory after process B exits");
    expect(runtime.unmap_process_region(process_a,0x1000U,0x1000U,&error)&&
           runtime.process_memory_bytes(process_a)==0U,
        "unmap a process region and release its memory budget");
    expect(!runtime.read_process_memory(process_a,0x1000U,read_a,&error),
        "reject accesses after a process region has been unmapped");
}

void test_scheduled_threads_execute_a64_code() {
    using namespace lucid;
    core::MemoryBus memory;
    std::string error;
    expect(memory.map_region(0x1000U,0x1000U,&error,
        core::MemoryPermission::ReadWriteExecute),
        "map executable memory for guest-thread execution");
    const std::array<std::uint32_t,3U> code{
        0xD2800540U, // MOVZ X0,#42
        0x91002000U, // ADD X0,X0,#8
        0x14000000U  // B .
    };
    std::array<std::uint8_t,12U> bytes{};
    for(std::size_t i=0U;i<code.size();++i)
        for(std::size_t b=0U;b<4U;++b)
            bytes[i*4U+b]=static_cast<std::uint8_t>((code[i]>>(b*8U))&0xFFU);
    expect(memory.write(0x1000U,bytes,&error),"write scheduled guest-thread A64 program");

    kernel::Runtime runtime;
    std::uint32_t process=0U,thread=0U,scheduled=0U;
    expect(runtime.create_process("a64-thread",process,&error),
        "create process for executable guest-thread test");
    expect(runtime.create_thread(process,0x1000U,0x8000U,8U,0U,thread,&error),
        "create a scheduled A64 guest thread");
    expect(runtime.schedule_next(scheduled,&error)&&scheduled==thread,
        "dispatch the A64 guest thread");
    kernel::ThreadRunReport report{};
    expect(runtime.run_current(memory,2U,report,&error),
        "execute the scheduled thread through the cached A64 interpreter");
    kernel::ThreadInfo info{};
    expect(runtime.get_thread(thread,info)&&info.state==kernel::ThreadState::Running&&
           info.context.x[0]==50U&&info.context.program_counter==0x1008U,
        "preserve CPU registers and PC after a bounded guest-thread run");
    expect(report.instructions_executed==2U&&report.instruction_budget_exhausted,
        "report a clean instruction-budget stop");
    expect(runtime.run_current(memory,3U,report,&error)&&
           report.instructions_executed==3U&&report.instruction_budget_exhausted,
        "resume the same running guest thread across a second budget");

    core::MemoryBus fault_memory;
    expect(fault_memory.map_region(0x3000U,0x1000U,&error),
        "map guest memory for unsupported-instruction fault test");
    const std::array<std::uint8_t,4U> bad{0xFFU,0xFFU,0xFFU,0xFFU};
    expect(fault_memory.write(0x3000U,bad,&error),
        "write unsupported A64 instruction for fault test");
    kernel::Runtime fault_runtime;
    std::uint32_t fault_process=0U,fault_thread=0U;
    expect(fault_runtime.create_process("fault-test",fault_process,&error)&&
           fault_runtime.create_thread(fault_process,0x3000U,0x9000U,1U,0U,
                                        fault_thread,&error)&&
           fault_runtime.schedule_next(scheduled,&error)&&scheduled==fault_thread,
        "create and dispatch a guest thread with unsupported code");
    expect(fault_runtime.run_current(fault_memory,1U,report,&error),
        "execute unsupported guest-thread instruction and report its fault");
    expect(report.stop_reason==cpu::StepResult::UnsupportedInstruction,
        "preserve the unsupported-instruction stop reason");
    expect(fault_runtime.get_thread(fault_thread,info)&&
           info.state==kernel::ThreadState::Faulted&&
           fault_runtime.current_thread_id()==0U,
        "faulted guest thread leaves the running slot without corrupting the scheduler");
}

void test_event_semaphore_and_mutex_primitives() {
    lucid::kernel::Runtime runtime;
    std::uint32_t process=0U, thread_a=0U, thread_b=0U, next=0U;
    std::string error;
    expect(runtime.create_process("sync-tests",process,&error),
        "create process for kernel synchronization tests");
    expect(runtime.create_thread(process,0x1000U,0x8000U,5U,0U,thread_a,&error)&&
           runtime.create_thread(process,0x2000U,0x9000U,10U,0U,thread_b,&error),
        "create two threads for event and mutex behavior");
    expect(runtime.schedule_next(next,&error)&&next==thread_a,
        "schedule first synchronization test thread");

    std::uint32_t event=0U;
    bool signaled=false;
    expect(runtime.create_event(process,false,false,event,&error),
        "create manual-reset event");
    expect(runtime.try_wait_event(process,event,signaled,&error)&&!signaled,
        "manual-reset event begins unsignaled");
    std::uint64_t event_id=0U;
    expect(runtime.resolve_handle(process,event,lucid::kernel::KernelObjectType::Event,event_id),
        "resolve event wait key");
    expect(runtime.block_current(event_id,next,&error)&&next==thread_b,
        "block current thread on event object wait key");
    expect(runtime.signal_event(process,event,&error),
        "signal event and wake matching waiters");
    lucid::kernel::ThreadInfo blocked_info{};
    expect(runtime.get_thread(thread_a,blocked_info)&&
           blocked_info.state==lucid::kernel::ThreadState::Ready,
        "event signal returns blocked thread to ready queue");
    expect(runtime.try_wait_event(process,event,signaled,&error)&&signaled,
        "manual-reset event remains signaled after observation");
    expect(runtime.try_wait_event(process,event,signaled,&error)&&signaled,
        "manual-reset event remains signaled for subsequent waiters");
    expect(runtime.clear_event(process,event,&error),
        "clear a manual-reset event");
    expect(runtime.try_wait_event(process,event,signaled,&error)&&!signaled,
        "cleared event returns to unsignaled state");

    std::uint32_t auto_event=0U;
    expect(runtime.create_event(process,true,true,auto_event,&error),
        "create initially signaled auto-reset event");
    expect(runtime.try_wait_event(process,auto_event,signaled,&error)&&signaled,
        "consume a signaled auto-reset event");
    expect(runtime.try_wait_event(process,auto_event,signaled,&error)&&!signaled,
        "auto-reset event clears after one successful wait");

    std::uint32_t semaphore=0U, previous=0U;
    bool acquired=false;
    expect(runtime.create_semaphore(process,1U,2U,semaphore,&error),
        "create semaphore with bounded initial count");
    expect(runtime.try_wait_semaphore(process,semaphore,acquired,&error)&&acquired,
        "consume an available semaphore permit");
    expect(runtime.try_wait_semaphore(process,semaphore,acquired,&error)&&!acquired,
        "report unavailable semaphore without blocking host thread");
    expect(runtime.release_semaphore(process,semaphore,2U,previous,&error)&&previous==0U,
        "release multiple permits and report previous count");
    expect(!runtime.release_semaphore(process,semaphore,1U,previous,&error),
        "reject semaphore release beyond configured maximum");
    expect(runtime.try_wait_semaphore(process,semaphore,acquired,&error)&&acquired,
        "consume released semaphore permit");

    std::uint32_t mutex=0U;
    expect(runtime.create_mutex(process,true,mutex,&error),
        "create recursive kernel mutex");
    expect(runtime.try_lock_mutex(process,mutex,thread_a,acquired,&error)&&acquired,
        "acquire an unowned mutex");
    expect(runtime.try_lock_mutex(process,mutex,thread_a,acquired,&error)&&acquired,
        "allow the owning thread to recursively acquire a recursive mutex");
    expect(!runtime.unlock_mutex(process,mutex,thread_b,&error),
        "reject mutex release by a non-owner thread");
    expect(runtime.unlock_mutex(process,mutex,thread_a,&error),
        "release one recursive mutex acquisition");
    expect(runtime.try_lock_mutex(process,mutex,thread_b,acquired,&error)&&!acquired,
        "prevent a competing thread from acquiring a held mutex");
    expect(runtime.unlock_mutex(process,mutex,thread_a,&error),
        "release the final recursive mutex acquisition");
    expect(runtime.try_lock_mutex(process,mutex,thread_b,acquired,&error)&&acquired,
        "allow another thread to acquire a released mutex");
    expect(runtime.unlock_mutex(process,mutex,thread_b,&error),
        "allow mutex owner to release ownership");

    expect(runtime.close_handle(process,event)&&runtime.close_handle(process,auto_event)&&
           runtime.close_handle(process,semaphore)&&runtime.close_handle(process,mutex),
        "close all synchronization-object handles");
    expect(runtime.handle_count()==0U,
        "remove synchronization handles and prune unreferenced objects");
    expect(!runtime.try_wait_event(process,event,signaled,&error),
        "reject event operations after handle closure");
}

void test_guest_svc_abi_executes_inside_process_runtime() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-svc-test", process, &error),
        "create a process for guest SVC integration");

    constexpr std::uint64_t code_base = 0x1000U;
    expect(runtime.map_process_region(process, code_base, 0x1000U,
        core::MemoryPermission::ReadWrite, &error),
        "map writable guest code for the SVC ABI test");

    const std::array<std::uint32_t, 5U> instructions{
        0xD4000041U, // SVC #0x02: Lucid GetProcessId
        0xD4000061U, // SVC #0x03: Lucid GetThreadId
        0xD4000201U, // SVC #0x10: GetCurrentProcessorNumber
        0xD40003C1U, // SVC #0x1E: GetSystemTick
        0xD4000021U  // SVC #0x01: Lucid ExitThread
    };
    std::array<std::uint8_t, 20U> code{};
    for (std::size_t index = 0U; index < instructions.size(); ++index) {
        for (std::size_t byte = 0U; byte < 4U; ++byte) {
            code[index * 4U + byte] = static_cast<std::uint8_t>(
                (instructions[index] >> (byte * 8U)) & 0xFFU);
        }
    }
    expect(runtime.write_process_memory(process, code_base, code, &error),
        "write real A64 SVC instructions into the process address space");
    expect(runtime.protect_process_region(process, code_base, 0x1000U,
        core::MemoryPermission::Read | core::MemoryPermission::Execute, &error),
        "make guest SVC code read-only and executable");

    std::uint32_t thread = 0U;
    expect(runtime.create_thread(process, code_base, 0x8000U, 12U,
        0U, thread, &error), "create the guest SVC test thread");
    std::uint32_t scheduled = 0U;
    expect(runtime.schedule_next(scheduled, &error) && scheduled == thread,
        "schedule the guest SVC test thread");

    kernel::ThreadRunReport report{};
    kernel::ThreadInfo info{};
    expect(runtime.run_current(1U, report, &error) &&
           runtime.get_thread(thread, info) &&
           report.instructions_executed == 1U &&
           info.context.x[0] == process &&
           info.context.program_counter == code_base + 4U &&
           info.context.system_registers.current_el() == 0U,
        "guest GetProcessId SVC returns to EL0 with the process ID in X0");

    expect(runtime.run_current(1U, report, &error) &&
           runtime.get_thread(thread, info) &&
           info.context.x[0] == thread &&
           info.context.program_counter == code_base + 8U,
        "guest GetThreadId SVC returns the calling thread ID");

    expect(runtime.run_current(1U, report, &error) &&
           runtime.get_thread(thread, info) &&
           info.context.x[0] == 0U &&
           info.context.system_registers.current_el() == 0U,
        "guest processor-number SVC reports the single virtual CPU");

    expect(runtime.run_current(1U, report, &error) &&
           runtime.get_thread(thread, info) &&
           info.context.x[0] == 4U,
        "guest system-tick SVC observes one tick per retired guest instruction");

    expect(runtime.run_current(1U, report, &error) &&
           runtime.get_thread(thread, info) &&
           info.state == kernel::ThreadState::Terminated &&
           report.stop_reason == cpu::StepResult::Halted &&
           runtime.current_thread_id() == 0U,
        "guest ExitThread SVC terminates the scheduled thread through the kernel");
}

void test_guest_yield_svc_switches_to_ready_thread() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-yield-test", process, &error),
        "create a process for guest yield integration");

    constexpr std::uint64_t first_code = 0x2000U;
    constexpr std::uint64_t second_code = 0x3000U;
    expect(runtime.map_process_region(process, first_code, 0x1000U,
        core::MemoryPermission::ReadWriteExecute, &error) &&
        runtime.map_process_region(process, second_code, 0x1000U,
        core::MemoryPermission::ReadWriteExecute, &error),
        "map executable code for two guest threads");
    const std::array<std::uint8_t, 4U> yield_svc{0x81U,0x00U,0x00U,0xD4U};
    const std::array<std::uint8_t, 4U> branch_loop{0x00U,0x00U,0x00U,0x14U};
    expect(runtime.write_process_memory(process, first_code, yield_svc, &error) &&
           runtime.write_process_memory(process, second_code, branch_loop, &error),
        "write guest yield and peer loop instructions");

    std::uint32_t yielding_thread = 0U;
    expect(runtime.create_thread(process, first_code, 0x8000U, 32U,
        0U, yielding_thread, &error),
        "create the guest thread that will yield");
    std::uint32_t scheduled = 0U;
    expect(runtime.schedule_next(scheduled, &error) &&
           scheduled == yielding_thread,
        "schedule the guest thread before adding its higher-priority peer");

    std::uint32_t peer_thread = 0U;
    expect(runtime.create_thread(process, second_code, 0x9000U, 1U,
        0U, peer_thread, &error),
        "create a higher-priority ready guest thread");
    kernel::ThreadRunReport report{};
    expect(runtime.run_current(1U, report, &error) &&
           runtime.current_thread_id() == peer_thread,
        "guest YieldThread SVC returns through the scheduler and dispatches the peer");

    kernel::ThreadInfo yielding_info{}, peer_info{};
    expect(runtime.get_thread(yielding_thread, yielding_info) &&
           runtime.get_thread(peer_thread, peer_info) &&
           yielding_info.state == kernel::ThreadState::Ready &&
           peer_info.state == kernel::ThreadState::Running,
        "guest yield preserves both thread states across a real context switch");
}

void test_guest_wait_event_blocks_and_retries_svc() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-event-svc", process, &error),
        "create process for guest event-wait SVC integration");

    constexpr std::uint64_t waiter_code = 0x1000U;
    constexpr std::uint64_t peer_code = 0x2000U;
    expect(runtime.map_process_region(process, waiter_code, 0x1000U,
               core::MemoryPermission::ReadWriteExecute, &error) &&
           runtime.map_process_region(process, peer_code, 0x1000U,
               core::MemoryPermission::ReadWriteExecute, &error),
        "map code for the guest event waiter and peer");

    const std::array<std::uint8_t, 20U> waiter_program{
        0xE5U,0x03U,0x00U,0xAAU, // MOV X5,X0: preserve event handle.
        0x61U,0x0AU,0x00U,0xD4U, // SVC #0x53: Lucid WaitEvent.
        0xE0U,0x03U,0x05U,0xAAU, // MOV X0,X5.
        0x41U,0x0BU,0x00U,0xD4U, // SVC #0x5A: Lucid CloseSyncHandle.
        0x21U,0x00U,0x00U,0xD4U  // SVC #0x01: Lucid ExitThread.
    };
    const std::array<std::uint8_t, 4U> peer_program{
        0x00U,0x00U,0x00U,0x14U // B .
    };
    expect(runtime.write_process_memory(process, waiter_code, waiter_program, &error) &&
           runtime.write_process_memory(process, peer_code, peer_program, &error),
        "write guest WaitEvent/ExitThread instructions and a peer loop");

    std::uint32_t event = 0U;
    expect(runtime.create_event(process, false, false, event, &error),
        "create an unsignaled manual-reset event for guest SVC waiting");

    std::uint32_t waiter = 0U;
    std::uint32_t peer = 0U;
    expect(runtime.create_thread(process, waiter_code, 0x4000U, 1U,
               event, waiter, &error) &&
           runtime.create_thread(process, peer_code, 0x5000U, 50U,
               0U, peer, &error),
        "create guest event waiter and lower-priority peer threads");
    std::uint32_t scheduled = 0U;
    expect(runtime.schedule_next(scheduled, &error) && scheduled == waiter,
        "schedule the guest thread with the highest priority");

    kernel::ThreadRunReport report{};
    expect(runtime.run_current(2U, report, &error) &&
           runtime.current_thread_id() == peer,
        "guest WaitEvent SVC blocks on the event and dispatches the peer");

    kernel::ThreadInfo waiter_info{};
    expect(runtime.get_thread(waiter, waiter_info) &&
           waiter_info.state == kernel::ThreadState::Blocked &&
           waiter_info.wait_key != 0U &&
           waiter_info.context.program_counter == waiter_code + 4U,
        "preserve the blocked thread at its original SVC for retry");

    expect(runtime.signal_event(process, event, &error),
        "signal the event and wake the blocked guest waiter");
    expect(runtime.get_thread(waiter, waiter_info) &&
           waiter_info.state == kernel::ThreadState::Ready,
        "event signal moves the guest waiter back to the ready queue");
    expect(runtime.yield_current(scheduled, &error) && scheduled == waiter,
        "scheduler selects the awakened higher-priority guest waiter");

    expect(runtime.run_current(4U, report, &error) &&
           runtime.get_thread(waiter, waiter_info) &&
           waiter_info.state == kernel::ThreadState::Terminated &&
           waiter_info.context.x[0] == 0U &&
           report.instructions_executed == 4U &&
           runtime.current_thread_id() == peer &&
           runtime.handle_count() == 0U,
        "guest waiter retries WaitEvent, closes its event handle, then exits through SVCs");
}

void test_guest_create_thread_svc_dispatches_child() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-create-thread", process, &error),
        "create process for guest thread-creation SVC test");

    constexpr std::uint64_t parent_code = 0x1000U;
    constexpr std::uint64_t child_code = 0x2000U;
    constexpr std::uint64_t parent_stack = 0x3000U;
    constexpr std::uint64_t child_stack = 0x4000U;
    constexpr std::size_t page_size = 0x1000U;
    expect(runtime.map_process_region(process, parent_code, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, child_code, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, parent_stack, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, child_stack, page_size,
               core::MemoryPermission::ReadWrite, &error),
        "map separate guest parent/child code and stack pages");

    const std::array<std::uint32_t, 7U> parent_program{
        0xD2840000U, // MOVZ X0,#0x2000: child entry point.
        0xD2800541U, // MOVZ X1,#42: child argument.
        0xD28A0002U, // MOVZ X2,#0x5000: child stack pointer.
        0xD2800023U, // MOVZ X3,#1: child priority.
        0xD4000E01U, // SVC #0x70: Lucid CreateThread.
        0xAA0003E5U, // MOV X5,X0: retain child thread ID.
        0xD4000081U  // SVC #0x04: YieldThread.
    };
    const std::array<std::uint32_t, 2U> child_program{
        0x91000400U, // ADD X0,X0,#1.
        0x14000000U  // B .
    };
    const auto encode_words = [](const auto& words) {
        std::vector<std::uint8_t> bytes(words.size() * 4U);
        for (std::size_t index = 0U; index < words.size(); ++index) {
            for (std::size_t byte = 0U; byte < 4U; ++byte) {
                bytes[index * 4U + byte] = static_cast<std::uint8_t>(
                    (words[index] >> (byte * 8U)) & 0xFFU);
            }
        }
        return bytes;
    };
    const auto parent_bytes = encode_words(parent_program);
    const auto child_bytes = encode_words(child_program);
    expect(runtime.write_process_memory(process, parent_code, parent_bytes, &error) &&
           runtime.write_process_memory(process, child_code, child_bytes, &error) &&
           runtime.protect_process_region(process, parent_code, page_size,
               core::MemoryPermission::Read | core::MemoryPermission::Execute, &error) &&
           runtime.protect_process_region(process, child_code, page_size,
               core::MemoryPermission::Read | core::MemoryPermission::Execute, &error),
        "install read/execute guest code for the parent and child");

    std::uint32_t parent_thread = 0U;
    std::uint32_t scheduled = 0U;
    expect(runtime.create_thread(process, parent_code,
               parent_stack + page_size, 5U, 0U,
               parent_thread, &error) &&
           runtime.schedule_next(scheduled, &error) && scheduled == parent_thread,
        "schedule the parent before it requests a new guest thread");

    kernel::ThreadRunReport report{};
    expect(runtime.run_current(parent_program.size(), report, &error) &&
           runtime.current_thread_id() != parent_thread,
        "guest CreateThread creates a ready child and YieldThread dispatches it");

    kernel::ThreadInfo parent_info{}, child_info{};
    expect(runtime.get_thread(parent_thread, parent_info) &&
           parent_info.state == kernel::ThreadState::Ready &&
           parent_info.context.x[5] != 0U,
        "return the child thread ID to the parent and preserve its ready state");
    const std::uint32_t child_thread =
        static_cast<std::uint32_t>(parent_info.context.x[5]);
    expect(runtime.get_thread(child_thread, child_info) &&
           child_info.state == kernel::ThreadState::Running &&
           child_info.context.program_counter == child_code &&
           child_info.context.sp == child_stack + page_size &&
           child_info.context.x[0] == 42U,
        "initialize child PC, writable stack, argument register and running scheduler state");

    expect(runtime.run_current(2U, report, &error) &&
           runtime.get_thread(child_thread, child_info) &&
           report.instructions_executed == 2U &&
           child_info.context.x[0] == 43U &&
           child_info.state == kernel::ThreadState::Running,
        "execute the child guest thread through the same process block cache");
}
void test_guest_create_process_svc_loads_elf_and_dispatches_child() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t parent_process = 0U;
    expect(runtime.create_process("guest-parent", parent_process, &error),
        "create a guest parent process for process-creation SVC testing");

    constexpr std::uint64_t parent_code = 0x1000U;
    constexpr std::uint64_t child_elf = 0x2000U;
    constexpr std::uint64_t child_name = 0x3000U;
    constexpr std::uint64_t parent_stack = 0x4000U;
    constexpr std::uint64_t child_stack = 0x7000U;
    constexpr std::size_t page_size = 0x1000U;
    expect(runtime.map_process_region(parent_process, parent_code, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(parent_process, child_elf, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(parent_process, child_name, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(parent_process, parent_stack, page_size,
               core::MemoryPermission::ReadWrite, &error),
        "map guest parent code, ELF input, child name and parent stack");

    auto elf = make_static_a64_elf();
    elf[0x100U] = 0x40U; elf[0x101U] = 0x05U;
    elf[0x102U] = 0x80U; elf[0x103U] = 0xD2U; // MOVZ X0,#42.
    constexpr std::array<std::uint8_t, 5U> name_bytes{'c','h','i','l','d'};
    expect(runtime.write_process_memory(parent_process, child_elf, elf, &error) &&
           runtime.write_process_memory(parent_process, child_name, name_bytes, &error),
        "write a static AArch64 ELF and child process name into parent memory");

    const std::array<std::uint32_t, 11U> parent_program{
        0xD2840000U, // MOVZ X0,#0x2000: child ELF pointer.
        0xD2802081U, // MOVZ X1,#0x104: ELF size.
        0xD28E0002U, // MOVZ X2,#0x7000: child stack base.
        0xD2820003U, // MOVZ X3,#0x1000: child stack size.
        0xD2860004U, // MOVZ X4,#0x3000: child name pointer.
        0xD28000A5U, // MOVZ X5,#5: child name length.
        0xD2800026U, // MOVZ X6,#1: child thread priority.
        0xD4000E21U, // SVC #0x71: Lucid CreateProcess.
        0xAA0003E8U, // MOV X8,X0: preserve child process ID.
        0xAA0103E9U, // MOV X9,X1: preserve child thread ID.
        0xD4000081U  // SVC #0x04: parent yields to child.
    };
    std::array<std::uint8_t, parent_program.size() * 4U> code{};
    for (std::size_t index = 0U; index < parent_program.size(); ++index) {
        for (std::size_t byte = 0U; byte < 4U; ++byte) {
            code[index * 4U + byte] = static_cast<std::uint8_t>(
                (parent_program[index] >> (byte * 8U)) & 0xFFU);
        }
    }
    expect(runtime.write_process_memory(parent_process, parent_code, code, &error) &&
           runtime.protect_process_region(parent_process, parent_code, page_size,
               core::MemoryPermission::Read | core::MemoryPermission::Execute, &error) &&
           runtime.protect_process_region(parent_process, child_name, page_size,
               core::MemoryPermission::Read, &error),
        "protect parent instructions RX and child process name read-only");

    std::uint32_t parent_thread = 0U;
    std::uint32_t scheduled = 0U;
    expect(runtime.create_thread(parent_process, parent_code,
               parent_stack + page_size, 5U, 0U,
               parent_thread, &error) &&
           runtime.schedule_next(scheduled, &error) && scheduled == parent_thread,
        "schedule parent guest code before its process-creation call");

    kernel::ThreadRunReport parent_report{};
    kernel::ThreadInfo parent_info{};
    expect(runtime.run_current(parent_program.size(), parent_report, &error) &&
           runtime.get_thread(parent_thread, parent_info) &&
           runtime.current_thread_id() != parent_thread,
        "guest CreateProcess loads a child image and YieldThread dispatches the child process");

    const auto child_process_id =
        static_cast<std::uint32_t>(parent_info.context.x[8]);
    const auto child_thread_id =
        static_cast<std::uint32_t>(parent_info.context.x[9]);
    kernel::ProcessInfo child_process_info{};
    kernel::ThreadInfo child_thread_info{};
    expect(child_process_id != 0U && child_thread_id != 0U &&
           runtime.get_process(child_process_id, child_process_info) &&
           child_process_info.name == "child" &&
           child_process_info.state == kernel::ProcessState::Active,
        "return a new active process ID and preserve its guest-supplied name");
    expect(runtime.get_thread(child_thread_id, child_thread_info) &&
           child_thread_info.process_id == child_process_id &&
           child_thread_info.state == kernel::ThreadState::Running &&
           child_thread_info.context.program_counter == 0x100000U &&
           child_thread_info.context.sp == child_stack + page_size,
        "load and schedule the child's ELF entry with its own process stack");

    std::array<std::uint8_t, 4U> child_text{}, parent_probe{};
    expect(runtime.read_process_memory(child_process_id, 0x100000U,
               child_text, &error) &&
           child_text[0] == 0x40U && child_text[1] == 0x05U &&
           child_text[2] == 0x80U && child_text[3] == 0xD2U,
        "copy the child ELF text into its independent process address space");
    expect(!runtime.read_process_memory(parent_process, 0x100000U,
               parent_probe, &error),
        "prevent the parent process from reading the child's private mapping");

    kernel::ThreadRunReport child_report{};
    expect(runtime.run_current(1U, child_report, &error) &&
           runtime.get_thread(child_thread_id, child_thread_info) &&
           child_report.instructions_executed == 1U &&
           child_thread_info.context.x[0] == 42U &&
           child_thread_info.state == kernel::ThreadState::Running,
        "execute child-process guest code through the process scheduler");

    expect(runtime.get_thread(parent_thread, parent_info) &&
           parent_info.state == kernel::ThreadState::Ready,
        "preserve the parent thread as ready after the child process is dispatched");
    expect(runtime.terminate_process(child_process_id, &error) &&
           runtime.process_memory_bytes(child_process_id) == 0U &&
           runtime.terminate_process(parent_process, &error),
        "release both parent and child address spaces on process termination");
}

void test_guest_svc_rejects_truncated_handles() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-handle-width", process, &error),
        "create process for guest handle-width validation");

    constexpr std::uint64_t code_base = 0x1000U;
    expect(runtime.map_process_region(process, code_base, 0x1000U,
               core::MemoryPermission::ReadWriteExecute, &error),
        "map executable code for guest handle-width test");

    const std::array<std::uint8_t, 8U> program{
        0x61U,0x0AU,0x00U,0xD4U, // SVC #0x53: WaitEvent.
        0x21U,0x00U,0x00U,0xD4U  // SVC #0x01: ExitThread.
    };
    expect(runtime.write_process_memory(process, code_base, program, &error),
        "write a guest program that attempts an invalid wide handle");

    std::uint32_t event = 0U;
    expect(runtime.create_event(process, false, false, event, &error),
        "create a valid event handle for alias protection testing");
    const std::uint64_t oversized_handle =
        0x100000000ULL | static_cast<std::uint64_t>(event);

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    expect(runtime.create_thread(process, code_base, 0x8000U, 5U,
               oversized_handle, thread, &error) &&
           runtime.schedule_next(scheduled, &error) && scheduled == thread,
        "start guest code with a 64-bit handle value whose low bits alias a real handle");

    kernel::ThreadRunReport report{};
    kernel::ThreadInfo info{};
    expect(runtime.run_current(2U, report, &error) &&
           runtime.get_thread(thread, info) &&
           info.state == kernel::ThreadState::Terminated &&
           report.instructions_executed == 2U &&
           info.context.x[0] == 1U,
        "reject the oversized event handle instead of truncating and blocking on it");

    std::uint64_t object_id = 0U;
    expect(runtime.resolve_handle(process, event,
               kernel::KernelObjectType::Event, object_id) &&
           runtime.close_handle(process, event) &&
           runtime.handle_count() == 0U,
        "keep the original event capability intact after rejecting the aliased value");
}

void test_guest_memory_svc_maps_protects_and_unmaps() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-memory-svc", process, &error),
        "create process for guest virtual-memory SVC integration");

    constexpr std::uint64_t code_base = 0x1000U;
    constexpr std::uint64_t stack_base = 0x3000U;
    constexpr std::uint64_t dynamic_base = 0x4000U;
    constexpr std::size_t page_size = 0x1000U;
    expect(runtime.map_process_region(process, code_base, page_size,
               core::MemoryPermission::ReadWrite, &error) &&
           runtime.map_process_region(process, stack_base, page_size,
               core::MemoryPermission::ReadWrite, &error),
        "map process code and stack before guest memory calls");

    const std::array<std::uint32_t, 12U> instructions{
        0xD2880000U, // MOVZ X0,#0x4000: mapping base.
        0xD2820001U, // MOVZ X1,#0x1000: mapping size.
        0xD2800062U, // MOVZ X2,#3: read/write permissions.
        0xD4000C01U, // SVC #0x60: Lucid MapMemory.
        0xD2880000U, // MOVZ X0,#0x4000.
        0xD2800022U, // MOVZ X2,#1: read-only permissions.
        0xD4000C41U, // SVC #0x62: Lucid ProtectMemory.
        0xD2880000U, // MOVZ X0,#0x4000.
        0xD2820001U, // MOVZ X1,#0x1000.
        0xD4000C21U, // SVC #0x61: Lucid UnmapMemory.
        0x14000000U, // B .
        0xD503201FU  // NOP (not reached within this test budget).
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
        "install read-only executable guest virtual-memory test code");

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    expect(runtime.create_thread(process, code_base, stack_base + page_size,
               5U, 0U, thread, &error) &&
           runtime.schedule_next(scheduled, &error) && scheduled == thread,
        "create and schedule the guest memory-management test thread");

    kernel::ThreadRunReport report{};
    expect(runtime.run_current(11U, report, &error) &&
           report.instructions_executed == 11U &&
           runtime.process_memory_bytes(process) == page_size * 2U,
        "guest MapMemory, ProtectMemory and UnmapMemory update real process mappings");

    std::array<std::uint8_t, 1U> byte{};
    expect(!runtime.read_process_memory(process, dynamic_base, byte, &error),
        "guest UnmapMemory removes the dynamic page from its own address space");
    kernel::ThreadInfo thread_info{};
    expect(runtime.get_thread(thread, thread_info) &&
           thread_info.state == kernel::ThreadState::Running &&
           thread_info.context.x[0] == 0U,
        "return success to the guest after unmapping its dynamic page");
}

void test_guest_semaphore_and_mutex_svc_operations() {
    using namespace lucid;
    kernel::Runtime runtime;
    std::string error;
    std::uint32_t process = 0U;
    expect(runtime.create_process("guest-sync-svc", process, &error),
        "create process for guest semaphore and mutex SVC tests");

    constexpr std::uint64_t code_base = 0x1000U;
    constexpr std::uint64_t stack_base = 0x3000U;
    constexpr std::size_t page_size = 0x1000U;
    expect(runtime.map_process_region(process, code_base, page_size,
               core::MemoryPermission::ReadWriteExecute, &error) &&
           runtime.map_process_region(process, stack_base, page_size,
               core::MemoryPermission::ReadWrite, &error),
        "map guest synchronization test code and stack");

    const std::array<std::uint32_t, 23U> instructions{
        0xD2800020U, // MOVZ X0,#1: semaphore initial count.
        0xD2800041U, // MOVZ X1,#2: semaphore maximum count.
        0xD4000A81U, // SVC #0x54: Lucid CreateSemaphore.
        0xAA0003E5U, // MOV X5,X0: preserve semaphore handle.
        0xAA0503E0U, // MOV X0,X5.
        0xD4000AC1U, // SVC #0x56: Lucid WaitSemaphore.
        0xAA0503E0U, // MOV X0,X5.
        0xD2800021U, // MOVZ X1,#1: release one permit.
        0xD4000AA1U, // SVC #0x55: Lucid ReleaseSemaphore.
        0xAA0503E0U, // MOV X0,X5.
        0xD4000AC1U, // SVC #0x56: consume the released permit.
        0xD2800000U, // MOVZ X0,#0: create non-recursive mutex.
        0xD4000AE1U, // SVC #0x57: Lucid CreateMutex.
        0xAA0003E6U, // MOV X6,X0: preserve mutex handle.
        0xAA0603E0U, // MOV X0,X6.
        0xD4000B01U, // SVC #0x58: Lucid LockMutex.
        0xAA0603E0U, // MOV X0,X6.
        0xD4000B21U, // SVC #0x59: Lucid UnlockMutex.
        0xAA0503E0U, // MOV X0,X5.
        0xD4000B41U, // SVC #0x5A: Lucid CloseSyncHandle.
        0xAA0603E0U, // MOV X0,X6.
        0xD4000B41U, // SVC #0x5A: Lucid CloseSyncHandle.
        0xD4000021U  // SVC #0x01: Lucid ExitThread.
    };
    std::array<std::uint8_t, instructions.size() * 4U> code{};
    for (std::size_t index = 0U; index < instructions.size(); ++index) {
        for (std::size_t byte = 0U; byte < 4U; ++byte) {
            code[index * 4U + byte] = static_cast<std::uint8_t>(
                (instructions[index] >> (byte * 8U)) & 0xFFU);
        }
    }
    expect(runtime.write_process_memory(process, code_base, code, &error),
        "write the guest semaphore and mutex instruction program");

    std::uint32_t thread = 0U;
    std::uint32_t scheduled = 0U;
    expect(runtime.create_thread(process, code_base, stack_base + page_size,
               6U, 0U, thread, &error) &&
           runtime.schedule_next(scheduled, &error) && scheduled == thread,
        "schedule the guest synchronization instruction program");

    kernel::ThreadRunReport report{};
    kernel::ThreadInfo info{};
    expect(runtime.run_current(instructions.size(), report, &error) &&
           runtime.get_thread(thread, info) &&
           info.state == kernel::ThreadState::Terminated &&
           report.instructions_executed == instructions.size() &&
           report.stop_reason == cpu::StepResult::Halted,
        "execute guest semaphore creation, permit wait/release, mutex lock/unlock and exit SVCs");

    const auto semaphore_handle =
        static_cast<std::uint32_t>(info.context.x[5]);
    const auto mutex_handle = static_cast<std::uint32_t>(info.context.x[6]);
    std::uint64_t semaphore_id = 0U;
    std::uint64_t mutex_id = 0U;
    expect(semaphore_handle != 0U && mutex_handle != 0U &&
           !runtime.resolve_handle(process, semaphore_handle,
               kernel::KernelObjectType::Semaphore, semaphore_id) &&
           !runtime.resolve_handle(process, mutex_handle,
               kernel::KernelObjectType::Mutex, mutex_id) &&
           info.context.x[0] == 0U && runtime.handle_count() == 0U,
        "guest SVCs return valid handles, release permits, lock/unlock, and close synchronization objects");
}

} // namespace

int main() {
    test_process_and_thread_creation();
    test_priority_scheduling_and_waits();
    test_process_owned_handles();
    test_event_semaphore_and_mutex_primitives();
    test_scheduled_threads_execute_a64_code();
    test_process_address_space_isolation_and_execution();
    test_static_elf_loads_into_private_process_and_runs();
    test_guest_svc_abi_executes_inside_process_runtime();
    test_guest_wait_event_blocks_and_retries_svc();
    test_guest_svc_rejects_truncated_handles();
    test_guest_create_thread_svc_dispatches_child();
    test_guest_create_process_svc_loads_elf_and_dispatches_child();
    test_guest_memory_svc_maps_protects_and_unmaps();
    test_guest_semaphore_and_mutex_svc_operations();
    test_guest_yield_svc_switches_to_ready_thread();
    if (failures != 0) {
        std::cerr << failures << " kernel runtime test(s) failed.\n";
        return 1;
    }
    std::cout << "All kernel runtime tests passed.\n";
    return 0;
}
