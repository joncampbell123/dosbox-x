#ifndef DOSBOX_AGENT_DEBUGGER_ADAPTER_H
#define DOSBOX_AGENT_DEBUGGER_ADAPTER_H

#include <cstdint>
#include <string>
#include <vector>

namespace dosbox_agent {

enum class MemorySpace {
    Segmented,
    Linear,
    Physical
};

struct SegmentedMemoryAddress {
    std::uint16_t segment = 0;
    std::uint32_t offset = 0;
};

struct MemoryAddress {
    MemorySpace space = MemorySpace::Segmented;
    std::uint16_t segment = 0;
    std::uint32_t offset = 0;
};

struct MemoryAccessError {
    std::string reason;
    std::uint32_t failing_offset = 0;
};

struct RegisterSnapshot {
    std::uint32_t eax = 0;
    std::uint32_t ebx = 0;
    std::uint32_t ecx = 0;
    std::uint32_t edx = 0;
    std::uint32_t esi = 0;
    std::uint32_t edi = 0;
    std::uint32_t ebp = 0;
    std::uint32_t esp = 0;
    std::uint16_t cs = 0;
    std::uint16_t ds = 0;
    std::uint16_t es = 0;
    std::uint16_t fs = 0;
    std::uint16_t gs = 0;
    std::uint16_t ss = 0;
    std::uint32_t instruction_pointer = 0;
    std::uint32_t flags = 0;
    std::string cpu_mode;
};

/* state.set_registers: one register to write. name is eax..esp, eip, eflags or a segment register
 * (cs, ds, es, fs, gs, ss); segment values are 16-bit selectors. */
struct RegisterWrite {
    std::string name;
    std::uint32_t value = 0;
};

struct TraceSample {
    MemoryAddress address;
    RegisterSnapshot registers;
    std::string instruction;
    std::string analysis;
};

enum class StepMode {
    Into,
    Over
};

enum class BreakpointKind {
    Execution,
    MemoryChange,
    Interrupt
};

struct NativeBreakpoint {
    std::uintptr_t handle = 0;
    BreakpointKind kind = BreakpointKind::Execution;
    MemoryAddress address;
    bool once = false;
    /* Interrupt breakpoints: the vector, and AH/AL to match (-1 matches any value). */
    int interrupt = -1;
    int ah = -1;
    int al = -1;
};

/* One keyboard event for input.keyboard: a key name (see DebuggerAdapter::QueueKeyEvents),
 * press or release, and the emulated time to wait after the previous event. */
struct KeyEvent {
    std::string key;
    bool pressed = true;
    std::uint32_t delay_ms = 0;
};

/* One mouse event for input.mouse: relative motion in mickeys, or a button (0 left, 1 right,
 * 2 middle) going down or up, after delay_ms of emulated time since the previous event. */
struct MouseEvent {
    enum class Kind { Move, Press, Release };
    Kind kind = Kind::Move;
    int dx = 0;
    int dy = 0;
    int button = 0;
    std::uint32_t delay_ms = 0;
};

/* video.capture: the video hardware state needed to turn video memory into a picture, and a range of
 * raw video memory (DOSBox-X keeps the four VGA planes interleaved: byte 4*a+p is plane p of address a). */
struct VideoState {
    int mode = 0;                   /* DOSBox-X VGAModes value */
    std::string mode_name;
    std::uint32_t width = 0;        /* the renderer's frame size */
    std::uint32_t height = 0;
    std::uint32_t display_start = 0;
    std::uint32_t scan_len = 0;
    bool chained = false;
    std::uint8_t misc_output = 0;
    std::vector<std::uint8_t> crtc;      /* registers 00h-18h */
    std::vector<std::uint8_t> seq;       /* 00h-04h */
    std::vector<std::uint8_t> gfx;       /* 00h-08h */
    std::vector<std::uint8_t> attr;      /* 00h-14h: palette 0-15, mode, overscan, plane enable, pel pan, color select */
    std::uint8_t dac_bits = 6;
    std::uint8_t dac_pel_mask = 0xFF;
    std::vector<std::uint8_t> dac_rgb;   /* 256 x R,G,B as the DAC holds them (dac_bits wide) */
    std::uint32_t memory_size = 0;
    std::uint32_t memory_offset = 0;
    std::vector<std::uint8_t> memory;
};

class DebuggerAdapter {
public:
    bool IsAvailable() const;
    bool RequireAvailable(std::string* error) const;
    bool IsShellReady() const;
    bool IsReadyForTargetStart() const;
    std::uint64_t EntryBreakpointSequence() const;
    bool Continue(std::string* error) const;
    bool Pause(std::string* error) const;
    bool StartTargetAtEntry(const std::string& command,
                            const std::vector<std::string>& arguments,
                            const std::string& workdir,
                            std::string* error) const;
    bool GetRegisters(RegisterSnapshot* registers, std::string* error) const;
    bool Step(StepMode mode, bool* continued, std::string* error) const;
    bool ReadMemory(const MemoryAddress& address,
                    std::size_t length,
                    std::vector<std::uint8_t>* data,
                    MemoryAccessError* access_error,
                    std::string* error) const;
    bool WriteMemory(const MemoryAddress& address,
                     const std::vector<std::uint8_t>& data,
                     std::vector<std::uint8_t>* after,
                     MemoryAccessError* access_error,
                     std::string* error) const;
    bool CreateBreakpoint(BreakpointKind kind,
                          const MemoryAddress& address,
                          bool once,
                          NativeBreakpoint* breakpoint,
                          MemoryAccessError* access_error,
                          std::string* error) const;
    bool CreateInterruptBreakpoint(int interrupt, int ah, int al, bool once,
                                   NativeBreakpoint* breakpoint, std::string* error) const;
    bool DeleteBreakpoint(const NativeBreakpoint& breakpoint, std::string* error) const;
    std::uintptr_t ConsumeLastBreakpointHandle() const;
    bool ExecuteDiagnosticCommand(const std::string& command,
                                  std::string* raw_output,
                                  std::string* error) const;
    bool StartTrace(const std::string& detail, std::uint32_t instruction_count, std::string* error) const;
    bool ReadTrace(std::vector<TraceSample>* samples, bool* active, std::string* error) const;
    bool StopTrace(std::size_t* event_count, std::string* error) const;
    bool IsTraceComplete() const;
    bool TerminateTarget(std::string* error) const;
    /* Schedules the events on the emulated keyboard controller at emulated-time offsets (each
     * event's delay_ms after the previous one), as if a user typed them. Rejects unknown key
     * names without queueing anything. *scheduled_ms is the offset of the last event. */
    bool QueueKeyEvents(const std::vector<KeyEvent>& events, std::uint64_t* scheduled_ms, std::string* error) const;
    static bool IsKnownKeyName(const std::string& name);
    /* Schedules mouse events the same way, through the emulated mouse driver (INT 33h), the PS/2
     * mouse and a serial mouse. */
    bool QueueMouseEvents(const std::vector<MouseEvent>& events, std::uint64_t* scheduled_ms, std::string* error) const;
    /* Saves the whole machine to a DOSBox-X .sav file, or replaces it with one, while stopped. */
    bool SaveMachineState(bool load, const std::string& path, std::string* error) const;
    bool CaptureVideo(std::uint32_t offset, std::uint32_t length, VideoState* state, std::string* error) const;
    /* Writes registers while stopped, all or none: a protected-mode selector that does not load leaves every
     * register as it was. Fills after with the registers as they are afterwards. */
    bool SetRegisters(const std::vector<RegisterWrite>& writes, RegisterSnapshot* after, std::string* error) const;
};

} // namespace dosbox_agent

#endif
