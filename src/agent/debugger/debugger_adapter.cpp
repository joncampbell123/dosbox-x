#include "config.h"

#if defined(C_DEBUG) && defined(C_DOSBOX_AGENT)
#include "dosbox.h"
#include "agent/debugger_adapter.h"
#include "agent/agent_bridge.h"

#if C_DEBUG
#include "cpu.h"
#include "debug.h"
#include "dos_inc.h"
#include "keyboard.h"
#include "mem.h"
#include "mouse.h"
#include "pic.h"
#include "paging.h"
#include "shell.h"
#include "vga.h"
#include "../../cpu/lazyflags.h"

extern bool ParseCommand(char* str);
extern char appname[];
extern char appargs[];
extern bool dos_program_running;
#endif

#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <vector>

/* src/debug/debug.cpp */
bool DEBUG_AgentSaveState(bool load, const std::string& file, std::string* error);
bool DEBUG_AgentCreateInterruptBreakpoint(uint8_t num, uint16_t ah, uint16_t al, bool once, uintptr_t* handle);

namespace dosbox_agent {

namespace {

bool RequireEmulationThread(std::string* error)
{
    if (AGENT_EmulationQueue().IsBoundToCurrentThread())
        return true;
    if (error != NULL)
        *error = "Debugger access was not dispatched on the emulation thread";
    return false;
}

void SetAccessError(MemoryAccessError* access_error,
                    const char* reason,
                    const std::uint32_t failing_offset)
{
    if (access_error == NULL)
        return;
    access_error->reason = reason;
    access_error->failing_offset = failing_offset;
}

std::string Trim(const std::string& value)
{
    const std::string::size_type first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return std::string();
    const std::string::size_type last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

bool IsReadOnlyDiagnosticCommand(const std::string& command)
{
    std::string normalized = Trim(command);
    for (std::string::iterator it = normalized.begin(); it != normalized.end(); ++it)
        *it = static_cast<char>(std::toupper(static_cast<unsigned char>(*it)));
    return normalized == "HELP" || normalized == "CPU" || normalized == "PIC";
}

#if C_DEBUG
bool ResolveSegmentedByte(const MemoryAddress& address,
                          const std::size_t index,
                          std::uint32_t* linear,
                          MemoryAccessError* access_error)
{
    const std::uint64_t raw_offset = static_cast<std::uint64_t>(address.offset) + index;
    if (raw_offset > (std::numeric_limits<std::uint32_t>::max)()) {
        SetAccessError(access_error, "address_overflow", address.offset);
        return false;
    }

    std::uint32_t offset = static_cast<std::uint32_t>(raw_offset);
    if (!cpu.pmode || (reg_flags & FLAG_VM)) {
        offset &= 0xffffu;
        *linear = (static_cast<std::uint32_t>(address.segment) << 4u) + offset;
        return true;
    }

    Descriptor descriptor;
    if (!cpu.gdt.GetDescriptor(address.segment, descriptor) || descriptor.Type() == 0 || !descriptor.saved.seg.p) {
        SetAccessError(access_error, "invalid_selector", static_cast<std::uint32_t>(raw_offset));
        return false;
    }

    if (!descriptor.Big())
        offset &= 0xffffu;

    const Bitu limit = descriptor.GetLimit();
    if ((!descriptor.GetExpandDown() && offset > limit) ||
        (descriptor.GetExpandDown() && offset <= limit)) {
        SetAccessError(access_error, "segment_limit", offset);
        return false;
    }

    const std::uint64_t resolved = static_cast<std::uint64_t>(descriptor.GetBase()) + offset;
    if (resolved > (std::numeric_limits<std::uint32_t>::max)()) {
        SetAccessError(access_error, "address_overflow", offset);
        return false;
    }
    *linear = static_cast<std::uint32_t>(resolved);
    return true;
}

bool ResolveLinearByte(const MemoryAddress& address,
                       const std::size_t index,
                       std::uint32_t* linear,
                       MemoryAccessError* access_error)
{
    const std::uint64_t resolved = static_cast<std::uint64_t>(address.offset) + index;
    if (resolved > (std::numeric_limits<std::uint32_t>::max)()) {
        SetAccessError(access_error, "address_overflow", address.offset);
        return false;
    }
    *linear = static_cast<std::uint32_t>(resolved);
    return true;
}

bool ResolveMemoryByte(const MemoryAddress& address,
                       const std::size_t index,
                       std::uint32_t* resolved,
                       MemoryAccessError* access_error)
{
    switch (address.space) {
    case MemorySpace::Segmented:
        return ResolveSegmentedByte(address, index, resolved, access_error);
    case MemorySpace::Linear:
    case MemorySpace::Physical:
        return ResolveLinearByte(address, index, resolved, access_error);
    }
    SetAccessError(access_error, "unsupported_address_space", address.offset);
    return false;
}

bool ReadResolvedByte(const MemoryAddress& address,
                      const std::uint32_t resolved,
                      std::uint8_t* value,
                      MemoryAccessError* access_error)
{
    if (address.space == MemorySpace::Physical) {
        if (resolved >= MemSize) {
            SetAccessError(access_error, "physical_out_of_range", resolved);
            return false;
        }
        *value = phys_readb(resolved);
        return true;
    }

    try {
        if (!mem_readb_checked(resolved, value))
            return true;
    } catch (const GuestPageFaultException&) {
    } catch (const GuestGenFaultException&) {
    }
    SetAccessError(access_error, "page_not_present", resolved);
    return false;
}

bool IsResolvedByteWritable(const MemoryAddress& address,
                            const std::uint32_t resolved,
                            MemoryAccessError* access_error)
{
    if (address.space == MemorySpace::Physical) {
        if (resolved < MemSize)
            return true;
        SetAccessError(access_error, "physical_out_of_range", resolved);
        return false;
    }

    if (get_tlb_write(resolved) != NULL)
        return true;
    SetAccessError(access_error, "write_not_mapped", resolved);
    return false;
}

void WriteResolvedByte(const MemoryAddress& address,
                       const std::uint32_t resolved,
                       const std::uint8_t value)
{
    if (address.space == MemorySpace::Physical)
        phys_writeb(resolved, value);
    else
        mem_writeb_inline(resolved, value);
}
#endif

} // namespace

bool DebuggerAdapter::IsAvailable() const
{
#if C_DEBUG
    return true;
#else
    return false;
#endif
}

bool DebuggerAdapter::RequireAvailable(std::string* error) const
{
    if (IsAvailable())
        return true;

    if (error != NULL)
        *error = "DEBUGGER_UNAVAILABLE: DOSBox-X was built without C_DEBUG";
    return false;
}

bool DebuggerAdapter::IsShellReady() const
{
#if C_DEBUG
    return first_shell != NULL && DOS_ShellGetPSP() != 0 && DOS_ShellAtPrompt();
#else
    return false;
#endif
}

bool DebuggerAdapter::IsReadyForTargetStart() const
{
#if C_DEBUG
    return IsShellReady() && DEBUG_AgentCanStartTarget();
#else
    return false;
#endif
}

std::uint64_t DebuggerAdapter::EntryBreakpointSequence() const
{
#if C_DEBUG
    return DEBUG_AgentEntryBreakpointSequence();
#else
    return 0;
#endif
}

bool DebuggerAdapter::Continue(std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;

#if C_DEBUG
    DEBUG_AgentClearLastBreakpoint();
    char command[] = "RUN";
    if (ParseCommand(command))
        return true;

    if (error != NULL)
        *error = "Debugger rejected RUN";
    return false;
#else
    return false;
#endif
}

bool DebuggerAdapter::Pause(std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;

#if C_DEBUG
    DEBUG_EnableDebugger();
    return true;
#else
    return false;
#endif
}

bool DebuggerAdapter::StartTargetAtEntry(const std::string& command,
                                         const std::vector<std::string>& arguments,
                                         const std::string& workdir,
                                         std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;

#if C_DEBUG
    if (!IsShellReady()) {
        if (error != NULL)
            *error = "DOS shell is not ready";
        return false;
    }
    dos.psp(DOS_ShellGetPSP());
    if (workdir.empty() || workdir.find('"') != std::string::npos) {
        if (error != NULL)
            *error = "Configured workdir cannot be mounted safely";
        return false;
    }

    const auto is_dos_token = [](const std::string& value) {
        if (value.empty())
            return false;
        for (std::string::const_iterator it = value.begin(); it != value.end(); ++it) {
            const unsigned char character = static_cast<unsigned char>(*it);
            if (!std::isalnum(character) && *it != '.' && *it != '_' && *it != '-')
                return false;
        }
        return true;
    };
    if (!is_dos_token(command)) {
        if (error != NULL)
            *error = "target.command must be a DOS filename without shell metacharacters";
        return false;
    }
    for (std::vector<std::string>::const_iterator it = arguments.begin(); it != arguments.end(); ++it) {
        if (!is_dos_token(*it)) {
            if (error != NULL)
                *error = "target.arguments must contain only DOS-safe tokens";
            return false;
        }
    }

    // The agent accepts one immutable, process-level C: mount. Re-running MOUNT
    // for every session is not idempotent: the DOS command reports an existing
    // drive through its normal output path and can leave a stale DOS error code.
    if (Drives[2] == NULL) {
        std::string mount_command = "MOUNT C \"" + workdir + "\"";
        first_shell->DoCommand(&mount_command[0]);
        if (Drives[2] == NULL) {
            if (error != NULL)
                *error = "Configured C drive mount did not become active";
            return false;
        }
    }
    if (!DOS_SetDrive(2)) {
        if (error != NULL)
            *error = "Configured C drive is unavailable";
        return false;
    }

    std::string debugbox_command = "DEBUGBOX " + command;
    for (std::vector<std::string>::const_iterator it = arguments.begin(); it != arguments.end(); ++it)
        debugbox_command += " " + *it;
    dos.errorcode = 0;
    first_shell->DoCommand(&debugbox_command[0]);
    // DEBUGBOX only returns once the target has ended, whether it exited by
    // itself or session.stop terminated it. If it never started, the session
    // is still starting and the server ignores this.
    AGENT_NotifyTargetExited();
    if (dos.errorcode != 0) {
        if (error != NULL)
            *error = "DOS target launch failed with error " + std::to_string(dos.errorcode);
        return false;
    }
    return true;
#else
    (void)command;
    (void)arguments;
    (void)workdir;
    return false;
#endif
}

bool DebuggerAdapter::GetRegisters(RegisterSnapshot* registers, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || registers == NULL)
        return false;

#if C_DEBUG
    registers->eax = reg_eax;
    registers->ebx = reg_ebx;
    registers->ecx = reg_ecx;
    registers->edx = reg_edx;
    registers->esi = reg_esi;
    registers->edi = reg_edi;
    registers->ebp = reg_ebp;
    registers->esp = reg_esp;
    registers->cs = SegValue(cs);
    registers->ds = SegValue(ds);
    registers->es = SegValue(es);
    registers->fs = SegValue(fs);
    registers->gs = SegValue(gs);
    registers->ss = SegValue(ss);
    registers->instruction_pointer = reg_eip;
    registers->flags = static_cast<std::uint32_t>(reg_flags);
    registers->cpu_mode = !cpu.pmode ? "real" : ((reg_flags & FLAG_VM) ? "v86" : "protected");
    return true;
#else
    return false;
#endif
}

bool DebuggerAdapter::Step(const StepMode mode, bool* continued, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || continued == NULL)
        return false;

#if C_DEBUG
    if (!DEBUG_AgentStep(mode == StepMode::Over, continued)) {
        if (error != NULL)
            *error = "Debugger is not stopped and ready to single-step";
        return false;
    }
    return true;
#else
    return false;
#endif
}

bool DebuggerAdapter::ReadMemory(const MemoryAddress& address,
                                 const std::size_t length,
                                 std::vector<std::uint8_t>* data,
                                 MemoryAccessError* access_error,
                                 std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || data == NULL || length == 0)
        return false;

#if C_DEBUG
    if (access_error != NULL)
        *access_error = MemoryAccessError();
    data->clear();
    data->reserve(length);
    for (std::size_t index = 0; index < length; ++index) {
        std::uint32_t resolved = 0;
        std::uint8_t value = 0;
        if (!ResolveMemoryByte(address, index, &resolved, access_error) ||
            !ReadResolvedByte(address, resolved, &value, access_error))
            return false;
        data->push_back(value);
    }
    return true;
#else
    (void)address;
    (void)length;
    (void)access_error;
    return false;
#endif
}

bool DebuggerAdapter::WriteMemory(const MemoryAddress& address,
                                  const std::vector<std::uint8_t>& data,
                                  std::vector<std::uint8_t>* after,
                                  MemoryAccessError* access_error,
                                  std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || after == NULL || data.empty())
        return false;

#if C_DEBUG
    if (access_error != NULL)
        *access_error = MemoryAccessError();
    std::vector<std::uint32_t> resolved_addresses;
    resolved_addresses.reserve(data.size());
    for (std::size_t index = 0; index < data.size(); ++index) {
        std::uint32_t resolved = 0;
        std::uint8_t unused = 0;
        if (!ResolveMemoryByte(address, index, &resolved, access_error) ||
            !ReadResolvedByte(address, resolved, &unused, access_error) ||
            !IsResolvedByteWritable(address, resolved, access_error))
            return false;
        resolved_addresses.push_back(resolved);
    }

    for (std::size_t index = 0; index < data.size(); ++index)
        WriteResolvedByte(address, resolved_addresses[index], data[index]);

    return ReadMemory(address, data.size(), after, access_error, error);
#else
    (void)address;
    (void)data;
    (void)access_error;
    return false;
#endif
}

bool DebuggerAdapter::CreateBreakpoint(const BreakpointKind kind,
                                       const MemoryAddress& address,
                                       const bool once,
                                       NativeBreakpoint* breakpoint,
                                       MemoryAccessError* access_error,
                                       std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || breakpoint == NULL)
        return false;

#if C_DEBUG
    if (access_error != NULL)
        *access_error = MemoryAccessError();
    std::uint8_t current_value = 0;
    std::vector<std::uint8_t> probe;
    if (!ReadMemory(address, 1, &probe, access_error, error))
        return false;
    current_value = probe[0];

    std::uintptr_t handle = 0;
    if (kind == BreakpointKind::Execution) {
        if (address.space != MemorySpace::Segmented) {
            if (error != NULL)
                *error = "Execution breakpoints currently require segmented addresses";
            return false;
        }
        if (!DEBUG_AgentCreateExecutionBreakpoint(address.segment, address.offset, once, &handle)) {
            if (error != NULL)
                *error = "Debugger rejected the execution breakpoint";
            return false;
        }
    } else {
#if C_HEAVY_DEBUG
        if (once) {
            if (error != NULL)
                *error = "memory_change breakpoints do not support once";
            return false;
        }
        if (address.space == MemorySpace::Physical) {
            if (error != NULL)
                *error = "Physical memory-change breakpoints are not supported by the debugger";
            return false;
        }
        const bool protected_mode = address.space == MemorySpace::Segmented && cpu.pmode && !(reg_flags & FLAG_VM);
        const bool linear = address.space == MemorySpace::Linear;
        if (!DEBUG_AgentCreateMemoryBreakpoint(address.segment, address.offset, protected_mode, linear, &handle)) {
            if (error != NULL)
                *error = "Debugger rejected the memory-change breakpoint";
            return false;
        }
        (void)current_value;
#else
        if (error != NULL)
            *error = "Memory-change breakpoints require C_HEAVY_DEBUG";
        return false;
#endif
    }

    breakpoint->handle = handle;
    breakpoint->kind = kind;
    breakpoint->address = address;
    breakpoint->once = once;
    return true;
#else
    (void)kind;
    (void)address;
    (void)once;
    (void)breakpoint;
    (void)access_error;
    return false;
#endif
}

bool DebuggerAdapter::CreateInterruptBreakpoint(const int interrupt,
                                                const int ah,
                                                const int al,
                                                const bool once,
                                                NativeBreakpoint* breakpoint,
                                                std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || breakpoint == NULL)
        return false;
    if (interrupt < 0 || interrupt > 0xFF || ah < -1 || ah > 0xFF || al < -1 || al > 0xFF) {
        if (error != NULL)
            *error = "Interrupt breakpoint values are out of range";
        return false;
    }
    /* The debugger's BPINT_ALL (0x100) matches any AH or AL. */
    std::uintptr_t handle = 0;
    if (!::DEBUG_AgentCreateInterruptBreakpoint(static_cast<uint8_t>(interrupt),
                                                static_cast<uint16_t>(ah < 0 ? 0x100 : ah),
                                                static_cast<uint16_t>(al < 0 ? 0x100 : al),
                                                once, &handle)) {
        if (error != NULL)
            *error = "Debugger rejected the interrupt breakpoint";
        return false;
    }
    breakpoint->handle = handle;
    breakpoint->kind = BreakpointKind::Interrupt;
    breakpoint->address = MemoryAddress();
    breakpoint->once = once;
    breakpoint->interrupt = interrupt;
    breakpoint->ah = ah;
    breakpoint->al = al;
    return true;
}

bool DebuggerAdapter::DeleteBreakpoint(const NativeBreakpoint& breakpoint, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;

#if C_DEBUG
    if (breakpoint.handle != 0 && DEBUG_AgentDeleteBreakpoint(breakpoint.handle))
        return true;
    if (error != NULL)
        *error = "Breakpoint no longer exists in the debugger";
    return false;
#else
    (void)breakpoint;
    return false;
#endif
}

std::uintptr_t DebuggerAdapter::ConsumeLastBreakpointHandle() const
{
#if C_DEBUG
    return DEBUG_AgentConsumeLastBreakpoint();
#else
    return 0;
#endif
}

bool DebuggerAdapter::ExecuteDiagnosticCommand(const std::string& command,
                                               std::string* raw_output,
                                               std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || raw_output == NULL)
        return false;

#if C_DEBUG
    if (!IsReadOnlyDiagnosticCommand(command)) {
        if (error != NULL)
            *error = "Only HELP, CPU, and PIC are permitted debugger diagnostics";
        return false;
    }

    std::vector<char> mutable_command(command.begin(), command.end());
    mutable_command.push_back('\0');
    if (!DEBUG_AgentBeginOutputCapture()) {
        if (error != NULL)
            *error = "Debugger output capture is already active";
        return false;
    }
    const bool accepted = ParseCommand(&mutable_command[0]);
    *raw_output = DEBUG_AgentEndOutputCapture();
    if (!accepted && error != NULL)
        *error = "Debugger rejected diagnostic command";
    return accepted;
#else
    (void)command;
    return false;
#endif
}

bool DebuggerAdapter::StartTrace(const std::string& detail,
                                 const std::uint32_t instruction_count,
                                 std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;

#if C_HEAVY_DEBUG
    if (detail != "short" && detail != "normal" && detail != "long" && detail != "csip") {
        if (error != NULL)
            *error = "Trace detail must be short, normal, long, or csip";
        return false;
    }
    if (!DEBUG_AgentStartTrace(instruction_count)) {
        if (error != NULL)
            *error = "A CPU trace is already active or instruction_count is invalid";
        return false;
    }
    return true;
#else
    (void)detail;
    (void)instruction_count;
    if (error != NULL)
        *error = "CPU trace requires C_HEAVY_DEBUG";
    return false;
#endif
}

bool DebuggerAdapter::ReadTrace(std::vector<TraceSample>* samples,
                                bool* active,
                                std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || samples == NULL || active == NULL)
        return false;

#if C_HEAVY_DEBUG
    std::vector<DEBUG_AgentTraceEvent> native_events;
    DEBUG_AgentCopyTraceEvents(&native_events);
    samples->clear();
    samples->reserve(native_events.size());
    for (std::vector<DEBUG_AgentTraceEvent>::const_iterator it = native_events.begin(); it != native_events.end(); ++it) {
        TraceSample sample;
        sample.address.space = MemorySpace::Segmented;
        sample.address.segment = it->cs;
        sample.address.offset = it->instruction_pointer;
        sample.registers.eax = it->eax;
        sample.registers.ebx = it->ebx;
        sample.registers.ecx = it->ecx;
        sample.registers.edx = it->edx;
        sample.registers.esi = it->esi;
        sample.registers.edi = it->edi;
        sample.registers.ebp = it->ebp;
        sample.registers.esp = it->esp;
        sample.registers.cs = it->cs;
        sample.registers.ds = it->ds;
        sample.registers.es = it->es;
        sample.registers.fs = it->fs;
        sample.registers.gs = it->gs;
        sample.registers.ss = it->ss;
        sample.registers.instruction_pointer = it->instruction_pointer;
        sample.registers.flags = it->flags;
        sample.registers.cpu_mode = !cpu.pmode ? "real" : ((reg_flags & FLAG_VM) ? "v86" : "protected");
        sample.instruction = Trim(it->instruction);
        sample.analysis = Trim(it->analysis);
        samples->push_back(sample);
    }
    *active = DEBUG_AgentTraceIsActive();
    return true;
#else
    (void)samples;
    (void)active;
    if (error != NULL)
        *error = "CPU trace requires C_HEAVY_DEBUG";
    return false;
#endif
}

bool DebuggerAdapter::StopTrace(std::size_t* event_count, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || event_count == NULL)
        return false;

#if C_HEAVY_DEBUG
    if (!DEBUG_AgentTraceIsActive()) {
        if (error != NULL)
            *error = "No CPU trace is active";
        return false;
    }
    std::uint32_t native_event_count = 0;
    if (!DEBUG_AgentStopTrace(&native_event_count)) {
        if (error != NULL)
            *error = "Debugger failed to stop the CPU trace";
        return false;
    }
    *event_count = native_event_count;
    return true;
#else
    if (error != NULL)
        *error = "CPU trace requires C_HEAVY_DEBUG";
    return false;
#endif
}

bool DebuggerAdapter::IsTraceComplete() const
{
#if C_HEAVY_DEBUG
    return !DEBUG_AgentTraceIsActive();
#else
    return false;
#endif
}

bool DebuggerAdapter::TerminateTarget(std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;

#if C_DEBUG
    // The target may have started child programs (launchers, installers,
    // menus). Ending only the innermost one would let its parents run on, and
    // DEBUGBOX would never return. So walk the programs from the current one
    // back to the target, the program DEBUGBOX started from the shell. If the
    // chain does not lead back to the shell, refuse rather than guess.
    static const std::size_t kMaxProgramDepth = 64;
    const std::uint16_t shell_psp = DOS_ShellGetPSP();
    std::vector<std::uint16_t> chain;   // innermost first
    for (std::uint16_t psp = dos.psp(); psp != shell_psp; psp = DOS_PSP(psp).GetParent()) {
        if (chain.size() >= kMaxProgramDepth || real_readw(psp, 0) != 0x20CD /* INT 20h */ ||
            std::find(chain.begin(), chain.end(), psp) != chain.end()) {
            if (error != NULL)
                *error = "The running program's PSP chain does not lead back to the DOS shell";
            return false;
        }
        chain.push_back(psp);
    }

    // Each EXEC saved its caller's stack in the caller's PSP, so guest programs
    // can be ended innermost first, one level at a time. A built-in program
    // such as COMMAND.COM runs as native code with its own emulation loop, so
    // only the programs above it are ended now. It then finishes by itself
    // (COMMAND /C returns once its child has ended), and the server calls this
    // again for the rest until DEBUGBOX returns.
    const std::vector<std::uint16_t>::const_iterator end_now =
            std::find_if(chain.begin(), chain.end(), PROGRAMS_IsBuiltinProgram);

#if C_HEAVY_DEBUG
    // A CPU trace ends with its target. Left active, it would keep counting
    // instructions in the DOS shell and, when its count ran out, break into
    // the debugger and strand the shell. The collected events stay readable.
    if (DEBUG_AgentTraceIsActive()) {
        std::uint32_t trace_event_count = 0;
        DEBUG_AgentStopTrace(&trace_event_count);
    }
#endif
    if (chain.begin() != end_now) {
        for (std::vector<std::uint16_t>::const_iterator psp = chain.begin(); psp != end_now; ++psp)
            DOS_Terminate(*psp, false, 0);

        // Keep the externally initiated exit equivalent to DOS INT 21h/AH=4Ch.
        // DOS_Terminate owns PSP/vector restoration; the interrupt handler owns
        // these process-lifecycle fields after it returns.
        dos_program_running = false;
        appname[0] = 0;
        appargs[0] = 0;
        reg_ax = 0x3e01;

        // DOS_Terminate prepares an IRET frame for the INT 20h/21h termination
        // handler. Agent termination bypasses that handler, so complete the same
        // frame transition before resuming the shell.
        const std::uint16_t return_stack_segment = SegValue(ss);
        const std::uint16_t return_instruction_pointer = real_readw(return_stack_segment, reg_sp);
        const std::uint16_t return_code_segment = real_readw(return_stack_segment, reg_sp + 2u);
        const std::uint16_t return_flags = real_readw(return_stack_segment, reg_sp + 4u);
        reg_sp += 6u;
        SegSet16(cs, return_code_segment);
        reg_ip = return_instruction_pointer;
        reg_flags = (reg_flags & 0xffff0000u) | return_flags;
    }

    if (DEBUG_AgentResumeAfterTerminate())
        return true;
    if (error != NULL)
        *error = "Debugger did not resume the DOS shell after target termination";
    return false;
#else
    return false;
#endif
}

namespace {

struct KeyName {
    const char* name;
    KBD_KEYS key;
};

/* Names follow the key labels of a US 101/102-key keyboard; letters and digits are themselves. */
const KeyName kKeyNames[] = {
    {"1", KBD_1}, {"2", KBD_2}, {"3", KBD_3}, {"4", KBD_4}, {"5", KBD_5},
    {"6", KBD_6}, {"7", KBD_7}, {"8", KBD_8}, {"9", KBD_9}, {"0", KBD_0},
    {"q", KBD_q}, {"w", KBD_w}, {"e", KBD_e}, {"r", KBD_r}, {"t", KBD_t},
    {"y", KBD_y}, {"u", KBD_u}, {"i", KBD_i}, {"o", KBD_o}, {"p", KBD_p},
    {"a", KBD_a}, {"s", KBD_s}, {"d", KBD_d}, {"f", KBD_f}, {"g", KBD_g},
    {"h", KBD_h}, {"j", KBD_j}, {"k", KBD_k}, {"l", KBD_l}, {"z", KBD_z},
    {"x", KBD_x}, {"c", KBD_c}, {"v", KBD_v}, {"b", KBD_b}, {"n", KBD_n}, {"m", KBD_m},
    {"f1", KBD_f1}, {"f2", KBD_f2}, {"f3", KBD_f3}, {"f4", KBD_f4}, {"f5", KBD_f5}, {"f6", KBD_f6},
    {"f7", KBD_f7}, {"f8", KBD_f8}, {"f9", KBD_f9}, {"f10", KBD_f10}, {"f11", KBD_f11}, {"f12", KBD_f12},
    {"esc", KBD_esc}, {"tab", KBD_tab}, {"backspace", KBD_backspace}, {"enter", KBD_enter},
    {"space", KBD_space}, {"lalt", KBD_leftalt}, {"ralt", KBD_rightalt}, {"lctrl", KBD_leftctrl},
    {"rctrl", KBD_rightctrl}, {"lshift", KBD_leftshift}, {"rshift", KBD_rightshift},
    {"capslock", KBD_capslock}, {"scrolllock", KBD_scrolllock}, {"numlock", KBD_numlock},
    {"grave", KBD_grave}, {"minus", KBD_minus}, {"equals", KBD_equals}, {"backslash", KBD_backslash},
    {"lbracket", KBD_leftbracket}, {"rbracket", KBD_rightbracket}, {"semicolon", KBD_semicolon},
    {"quote", KBD_quote}, {"period", KBD_period}, {"comma", KBD_comma}, {"slash", KBD_slash},
    {"lessthan", KBD_extra_lt_gt}, {"printscreen", KBD_printscreen}, {"pause", KBD_pause},
    {"insert", KBD_insert}, {"home", KBD_home}, {"pageup", KBD_pageup}, {"delete", KBD_delete},
    {"end", KBD_end}, {"pagedown", KBD_pagedown},
    {"left", KBD_left}, {"up", KBD_up}, {"down", KBD_down}, {"right", KBD_right},
    {"kp1", KBD_kp1}, {"kp2", KBD_kp2}, {"kp3", KBD_kp3}, {"kp4", KBD_kp4}, {"kp5", KBD_kp5},
    {"kp6", KBD_kp6}, {"kp7", KBD_kp7}, {"kp8", KBD_kp8}, {"kp9", KBD_kp9}, {"kp0", KBD_kp0},
    {"kpdivide", KBD_kpdivide}, {"kpmultiply", KBD_kpmultiply}, {"kpminus", KBD_kpminus},
    {"kpplus", KBD_kpplus}, {"kpenter", KBD_kpenter}, {"kpperiod", KBD_kpperiod},
    {"lwindows", KBD_lwindows}, {"rwindows", KBD_rwindows}, {"menu", KBD_rwinmenu},
};

bool LookupKey(const std::string& name, KBD_KEYS* key)
{
    for (std::size_t index = 0; index < sizeof(kKeyNames) / sizeof(kKeyNames[0]); ++index) {
        if (name == kKeyNames[index].name) {
            *key = kKeyNames[index].key;
            return true;
        }
    }
    return false;
}

void DeliverAgentKey(Bitu value)
{
    KEYBOARD_AddKey(static_cast<KBD_KEYS>(value & 0xffffu), (value & 0x10000u) != 0);
}

} // namespace

bool DebuggerAdapter::IsKnownKeyName(const std::string& name)
{
    KBD_KEYS key = KBD_NONE;
    return LookupKey(name, &key);
}

bool DebuggerAdapter::QueueKeyEvents(const std::vector<KeyEvent>& events, std::uint64_t* scheduled_ms, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;
    std::vector<KBD_KEYS> keys(events.size(), KBD_NONE);
    for (std::size_t index = 0; index < events.size(); ++index) {
        if (!LookupKey(events[index].key, &keys[index])) {
            if (error != NULL)
                *error = "Unknown key name: " + events[index].key;
            return false;
        }
    }
    std::uint64_t offset = 0;
    for (std::size_t index = 0; index < events.size(); ++index) {
        offset += events[index].delay_ms;
        const Bitu value = static_cast<Bitu>(keys[index]) | (events[index].pressed ? 0x10000u : 0u);
        /* PIC events fire in order of their time, and in order of insertion at equal times. */
        PIC_AddEvent(DeliverAgentKey, static_cast<pic_tickindex_t>(offset), value);
    }
    if (scheduled_ms != NULL)
        *scheduled_ms = offset;
    return true;
}

namespace {

/* Mouse events wait here until their PIC event fires; the event's value is the key. A map rather
 * than a queue, because two requests' events can interleave in time. */
std::map<Bitu, MouseEvent>& PendingMouseEvents()
{
    static std::map<Bitu, MouseEvent> pending;
    return pending;
}

void DeliverAgentMouse(Bitu id)
{
    std::map<Bitu, MouseEvent>& pending = PendingMouseEvents();
    const std::map<Bitu, MouseEvent>::iterator found = pending.find(id);
    if (found == pending.end())
        return;
    const MouseEvent event = found->second;
    pending.erase(found);
    switch (event.kind) {
    case MouseEvent::Kind::Move:
        Mouse_AgentMoved(event.dx, event.dy);
        break;
    case MouseEvent::Kind::Press:
        Mouse_ButtonPressed(static_cast<uint8_t>(event.button));
        break;
    case MouseEvent::Kind::Release:
        Mouse_ButtonReleased(static_cast<uint8_t>(event.button));
        break;
    }
}

} // namespace

bool DebuggerAdapter::QueueMouseEvents(const std::vector<MouseEvent>& events, std::uint64_t* scheduled_ms, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;
    for (std::size_t index = 0; index < events.size(); ++index) {
        if (events[index].kind != MouseEvent::Kind::Move && (events[index].button < 0 || events[index].button > 2)) {
            if (error != NULL)
                *error = "Mouse button must be 0 (left), 1 (right), or 2 (middle)";
            return false;
        }
    }
    static Bitu next_id = 1;
    std::uint64_t offset = 0;
    for (std::size_t index = 0; index < events.size(); ++index) {
        offset += events[index].delay_ms;
        const Bitu id = next_id++;
        PendingMouseEvents()[id] = events[index];
        PIC_AddEvent(DeliverAgentMouse, static_cast<pic_tickindex_t>(offset), id);
    }
    if (scheduled_ms != NULL)
        *scheduled_ms = offset;
    return true;
}

bool DebuggerAdapter::CaptureVideo(std::uint32_t offset, std::uint32_t length, VideoState* state, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || state == NULL)
        return false;
    if (vga.mem.linear == NULL || offset >= vga.mem.memsize) {
        if (error != NULL)
            *error = "Video memory offset is beyond the video memory";
        return false;
    }
    state->mode = static_cast<int>(vga.mode);
    state->mode_name = (vga.mode < M_MAX && mode_texts[vga.mode] != NULL) ? mode_texts[vga.mode] : "?";
    state->width = static_cast<std::uint32_t>(vga.draw.width);
    state->height = static_cast<std::uint32_t>(vga.draw.height);
    state->display_start = static_cast<std::uint32_t>(vga.config.display_start);
    state->scan_len = static_cast<std::uint32_t>(vga.config.scan_len);
    state->chained = vga.config.chained;
    state->misc_output = vga.misc_output;
    const VGA_Crtc& c = vga.crtc;
    state->crtc = {c.horizontal_total, c.horizontal_display_end, c.start_horizontal_blanking, c.end_horizontal_blanking,
                   c.start_horizontal_retrace, c.end_horizontal_retrace, c.vertical_total, c.overflow,
                   c.preset_row_scan, c.maximum_scan_line, c.cursor_start, c.cursor_end, c.start_address_high,
                   c.start_address_low, c.cursor_location_high, c.cursor_location_low, c.vertical_retrace_start,
                   c.vertical_retrace_end, c.vertical_display_end, c.offset, c.underline_location,
                   c.start_vertical_blanking, c.end_vertical_blanking, c.mode_control, c.line_compare};
    state->seq = {vga.seq.reset, vga.seq.clocking_mode, vga.seq.map_mask, vga.seq.character_map_select,
                  vga.seq.memory_mode};
    state->gfx = {vga.gfx.set_reset, vga.gfx.enable_set_reset, vga.gfx.color_compare, vga.gfx.data_rotate,
                  vga.gfx.read_map_select, vga.gfx.mode, vga.gfx.miscellaneous, vga.gfx.color_dont_care,
                  vga.gfx.bit_mask};
    state->attr.assign(vga.attr.palette, vga.attr.palette + 16);
    state->attr.push_back(vga.attr.mode_control);
    state->attr.push_back(vga.attr.overscan_color);
    state->attr.push_back(vga.attr.color_plane_enable);
    state->attr.push_back(vga.attr.horizontal_pel_panning);
    state->attr.push_back(vga.attr.color_select);
    state->dac_bits = vga.dac.bits;
    state->dac_pel_mask = vga.dac.pel_mask;
    state->dac_rgb.clear();
    for (unsigned int index = 0; index < 256; ++index) {
        state->dac_rgb.push_back(vga.dac.rgb[index].red);
        state->dac_rgb.push_back(vga.dac.rgb[index].green);
        state->dac_rgb.push_back(vga.dac.rgb[index].blue);
    }
    state->memory_size = vga.mem.memsize;
    state->memory_offset = offset;
    const std::uint32_t available = vga.mem.memsize - offset;
    state->memory.assign(vga.mem.linear + offset, vga.mem.linear + offset + std::min(length, available));
    return true;
}

/* Loads a code segment selector the way a far JMP would, without the privilege change: protected mode needs a
 * present code segment descriptor whose RPL matches the current privilege level. */
static bool AgentLoadCodeSegment(std::uint16_t selector, std::string* error)
{
    if (!cpu.pmode || (reg_flags & FLAG_VM)) {
        Segs.val[cs] = selector;
        Segs.phys[cs] = static_cast<PhysPt>(selector) << 4u;
        CPU_SegUpdateFast(cs);
        if (reg_flags & FLAG_VM)
            CPU_SetSegV86Hidden(cs);
        return true;
    }
    Descriptor desc;
    if ((selector & 0xfffcu) == 0 || !cpu.gdt.GetDescriptor(selector, desc)) {
        *error = "cs selector is null or beyond the descriptor table";
        return false;
    }
    switch (desc.Type()) {
    case DESC_CODE_N_NC_A: case DESC_CODE_N_NC_NA: case DESC_CODE_R_NC_A: case DESC_CODE_R_NC_NA:
    case DESC_CODE_N_C_A: case DESC_CODE_N_C_NA: case DESC_CODE_R_C_A: case DESC_CODE_R_C_NA:
        break;
    default:
        *error = "cs selector does not name a code segment";
        return false;
    }
    if (!desc.saved.seg.p) {
        *error = "cs selector names a segment that is not present";
        return false;
    }
    if ((selector & 3u) != cpu.cpl) {
        *error = "cs selector RPL must equal the current privilege level";
        return false;
    }
    Segs.expanddown[cs] = desc.GetExpandDown();
    CPU_SetSegAR(cs,desc.GetAccessRights());
    Segs.limit[cs] = do_seg_limits ? static_cast<PhysPt>(desc.GetLimit()) : static_cast<PhysPt>(~0UL);
    Segs.phys[cs] = desc.GetBase();
    CPU_SegUpdateFast(cs);
    cpu.code.big = desc.Big() > 0;
    Segs.val[cs] = selector;
    return true;
}

bool DebuggerAdapter::SetRegisters(const std::vector<RegisterWrite>& writes, RegisterSnapshot* after, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error) || after == NULL)
        return false;

#if C_DEBUG
    /* Everything a write can touch, so that a selector that fails to load undoes the writes before it. */
    const CPU_Regs saved_regs = cpu_regs;
    const Segments saved_segs = Segs;
    const bool saved_code_big = cpu.code.big;
    const bool saved_stack_big = cpu.stack.big;
    const Bitu saved_stack_mask = cpu.stack.mask;
    const Bitu saved_stack_notmask = cpu.stack.notmask;
    const Bitu saved_exception_which = cpu.exception.which;
    const Bitu saved_exception_error = cpu.exception.error;
    const Bits saved_direction = cpu.direction;

    FillFlags();   /* the flags are exact in reg_flags from here on */
    std::string failure;
    for (std::vector<RegisterWrite>::const_iterator write = writes.begin(); write != writes.end() && failure.empty(); ++write) {
        const std::string& name = write->name;
        const std::uint32_t value = write->value;
        if (name == "eax") reg_eax = value;
        else if (name == "ebx") reg_ebx = value;
        else if (name == "ecx") reg_ecx = value;
        else if (name == "edx") reg_edx = value;
        else if (name == "esi") reg_esi = value;
        else if (name == "edi") reg_edi = value;
        else if (name == "ebp") reg_ebp = value;
        else if (name == "esp") reg_esp = value;
        else if (name == "eip") reg_eip = value;
        else if (name == "eflags") CPU_SetFlags(value, FMASK_ALL);   /* not VM, RF or the reserved bits */
        else if (name == "cs") {
            if (!AgentLoadCodeSegment(static_cast<std::uint16_t>(value), &failure))
                break;
        } else {
            SegNames segment = ds;
            if (name == "ds") segment = ds;
            else if (name == "es") segment = es;
            else if (name == "fs") segment = fs;
            else if (name == "gs") segment = gs;
            else if (name == "ss") segment = ss;
            else {
                failure = "Unknown register " + name;
                break;
            }
            if (CPU_SetSegGeneral(segment, static_cast<std::uint16_t>(value)))
                failure = name + " selector does not load (it would raise exception " +
                          std::to_string(static_cast<unsigned long>(cpu.exception.which)) + ")";
        }
    }
    if (!failure.empty()) {
        cpu_regs = saved_regs;
        Segs = saved_segs;
        cpu.code.big = saved_code_big;
        cpu.stack.big = saved_stack_big;
        cpu.stack.mask = saved_stack_mask;
        cpu.stack.notmask = saved_stack_notmask;
        cpu.exception.which = saved_exception_which;
        cpu.exception.error = saved_exception_error;
        cpu.direction = saved_direction;
        if (error != NULL)
            *error = failure;
        return false;
    }
    return GetRegisters(after, error);
#else
    (void)writes;
    return false;
#endif
}

bool DebuggerAdapter::SaveMachineState(bool load, const std::string& path, std::string* error) const
{
    if (!RequireAvailable(error) || !RequireEmulationThread(error))
        return false;
    return ::DEBUG_AgentSaveState(load, path, error);
}

} // namespace dosbox_agent
#endif // defined(C_DEBUG) && defined(C_DOSBOX_AGENT)
