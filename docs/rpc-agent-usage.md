# DOSBox-X Debugger Agent 使用手册

本文面向需要调用 DOSBox-X 调试后端的 AI Agent。目标是让 Agent 通过结构化 RPC 对 DOS 程序进行动态逆向：启动目标、停在入口、设置断点、运行到断点、读取寄存器和内存、单步、收集 trace，并在有明确前置条件时修改 guest memory。

Agent 不应依赖 DOSBox-X 窗口、stdout、`LOGCPU.TXT` 或 debugger 的人类可读文本来获得核心状态。正式数据必须来自 JSON-RPC；`debugger.execute_command` 只用于有限的只读诊断。

## 1. 运行模型

```text
Agent
  |
  | Python client 或 JSON-RPC 2.0
  v
DOSBox-X named pipe agent
  |
  | emulation-thread queue
  v
DOSBox-X debugger / emulator
  |
  v
DOS program
```

一次分析通常包含两个进程角色：

1. Agent 启动一个 DOSBox-X 进程，并传入 `--agent-config <path>`。
2. Agent 通过配置中的本地 endpoint 发送 JSON-RPC 请求：Windows 上是 named pipe，Linux/macOS 上是 Unix domain socket。

v1 的约束：

- 支持 Windows（`named_pipe`）和 Linux/macOS（`unix_socket`）。
- DOSBox-X 调试器平时是终端（curses）界面。Agent 控制时不需要这个界面：`[dosbox]` 中的 `debugger headless` 默认为 `auto`，当以 `--agent-config` 启动且没有终端时，调试器以 headless 方式运行，只由 Agent（或 MCP server）控制，调试器输出写入日志。设为 `true` 时总是 headless 并忽略调试器热键；设为 `false` 时，Linux/macOS 上必须在终端中启动 DOSBox-X，否则 `session.start` 会因等不到入口断点而超时。
- endpoint 只允许当前用户访问：named pipe 使用仅限当前用户的 ACL；Unix socket 文件权限为 `0600`，并检查连接方的 uid。不开放未认证 TCP。
- 一个 DOSBox-X 进程只有一个活动 session 和一个受控的 `C:` mount。
- `session.start` 固定在 `entry` 停止。
- target 必须是 DOS 安全文件名，例如 `GAME.COM`；不能传宿主机路径或 shell 命令。
- `session.start` 会等待入口停止后才返回；这不是一个只返回 operation id 的后台启动调用。
- `execution.continue`、`execution.pause`、`session.stop` 返回 `operation_id`，终态通过 `execution.wait` 获取。

## 2. 准备分析目录

建议为每次分析创建一个新的 runtime 目录，并只把待分析程序和必要的数据文件复制进去：

```text
reverse/
  configs/
    game.env
  runtime/
    GAME.COM
    DATA.DAT
```

`dosbox_workdir` 必须是受控目录。`session.start` 的 `mounts[0].host_path` 必须解析为同一个目录，不能临时切换到其他路径。目标程序和参数应使用 DOS 目录中的名字：

```python
session = agent.start(
    "GAME.COM",
    ["LEVEL1", "-DEBUG"],
    mount_path=workdir,
)
```

`target.command` 和 `target.arguments` 只允许字母、数字、`.`、`_`、`-`，因此应在启动前完成文件准备，不要把 `C:\...`、引号、重定向或 shell 元字符传给 RPC。

## 3. 配置文件

配置来自显式的 `.env` 文件。server 和 Python client 都不会从系统环境变量读取 endpoint、目标程序、工作目录或超时。

生产配置使用绝对路径：

```env
transport=named_pipe
endpoint=\\.\pipe\dosbox-agent-game-01
dosbox_executable=D:\workspace\dosbox-x\bin\x64\Agent Debug SDL2\dosbox-x.exe
dosbox_workdir=D:\workspace\reverse\game-01
profile=production
request_timeout_ms=5000
max_message_bytes=1048576
max_memory_read_bytes=65536
max_trace_events=10000
```

Linux/macOS 的生产配置：

```env
transport=unix_socket
endpoint=/tmp/dosbox-agent-game-01.sock
dosbox_executable=/home/user/dosbox-x/src/dosbox-x
dosbox_workdir=/home/user/reverse/game-01
profile=production
request_timeout_ms=5000
max_message_bytes=1048576
max_memory_read_bytes=65536
max_trace_events=10000
```

如果上一个 DOSBox-X 异常退出而留下了 socket 文件，下一个进程启动时会替换它；但如果该 endpoint 仍有进程在监听，或该路径是普通文件，启动会失败而不会删除它。

配置键说明：

| 键 | 说明 |
| --- | --- |
| `transport` | Windows 使用 `named_pipe`；Linux/macOS 使用 `unix_socket`。 |
| `endpoint` | Windows named pipe 名称，或 Unix socket 文件的绝对路径（macOS 上最长 103 字节，Linux 上 107 字节）。每个并行 DOSBox-X 进程应使用不同 endpoint。 |
| `dosbox_executable` | 要启动的 DOSBox-X 可执行文件绝对路径。 |
| `dosbox_workdir` | 唯一受控的 `C:` mount 目录绝对路径。 |
| `profile` | `production` 或 `test`；正式 Agent 使用 `production`。 |
| `request_timeout_ms` | server 等待 emulation-thread 操作的上限。 |
| `max_message_bytes` | 单条 JSON request/response 的消息上限。 |
| `max_memory_read_bytes` | 单次 `memory.read` 和 `memory.write` 的最大字节数。 |
| `max_trace_events` | session trace store 的最大事件数。 |

`profile=test` 只用于仓库测试夹具。生产配置使用相对的 executable 或 workdir 会被拒绝；不要通过把路径放进 `tests` 目录来绕过校验。

## 4. 启动 DOSBox-X

PowerShell 示例：

```powershell
$config = 'D:\workspace\reverse\configs\game.env'
$process = Start-Process `
    -FilePath 'D:\workspace\dosbox-x\bin\x64\Agent Debug SDL2\dosbox-x.exe' `
    -ArgumentList @('--agent-config', $config) `
    -WindowStyle Hidden `
    -PassThru

# 等待进程完成 DOS shell 和 debugger 初始化。
Start-Sleep -Seconds 2
```

Linux/macOS 示例。先用 `./configure --enable-debug --enable-dosbox_agent` 构建。由自动化程序启动时没有终端，调试器会自动以 headless 方式运行：

```sh
./src/dosbox-x --agent-config "$HOME/reverse/configs/game.env" < /dev/null
```

如果想同时看到调试器的终端界面，就从终端中启动，或用伪终端包装：

```sh
# Linux (util-linux script)
script -qec "./src/dosbox-x --agent-config $HOME/reverse/configs/game.env" /dev/null
# macOS (BSD script)
script -q /dev/null ./src/dosbox-x --agent-config "$HOME/reverse/configs/game.env"
```

Agent 应通过进程句柄、named pipe readiness 或有限的启动等待确认 DOSBox-X 已经启动。不要无限重试 RPC，也不要把带副作用的请求自动重发。

Python Agent 通常在 `finally` 中关闭 client、停止 session，并回收 DOSBox-X 进程：

```python
process = subprocess.Popen(
    [str(config.dosbox_executable), "--agent-config", str(config.path)],
    cwd=repository_root,
    creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
)
try:
    # 连接并进行 RPC 分析
    ...
finally:
    client.close()
    if process.poll() is None:
        process.kill()
    process.wait()
```

## 5. Python client 快速开始

仓库当前的 Python client 位于 `client/python`，还没有独立安装包。Agent 脚本可将该目录加入自身模块搜索路径：

```python
from pathlib import Path
import sys

repository_root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(repository_root / "client" / "python"))

from dosbox_agent import AgentClient, MemoryAddress

config_path = repository_root / "reverse" / "configs" / "game.env"
workdir = Path(r"D:\workspace\reverse\game-01")

with AgentClient.from_config(config_path) as agent:
    capabilities = agent.capabilities()
    session = agent.start("GAME.COM", mount_path=workdir)
    print(session.id, session.state, session.stop_reason)

    registers = agent.get_registers(session.id)
    code = agent.read_memory(
        session.id,
        MemoryAddress.segmented(registers.segments["cs"], registers.instruction_pointer),
        32,
    )
    print(registers)
    print(code.data.hex(), code.sha256)

    stop = agent.stop(session.id)
    stopped = agent.wait(session.id, stop.id, timeout_ms=5000)
    while stopped.running:
        stopped = agent.wait(session.id, stop.id, timeout_ms=5000)
```

关键返回对象是 typed model，不需要 Agent 手动解析 JSON 或 base64：

- `Session`：`id`、`state`、`state_revision`、`stop_reason`。
- `RegisterSnapshot`：`general`、`segments`、`instruction_pointer`、`flags`、`cpu_mode`。
- `MemoryRead`：`address`、`data: bytes`、`sha256`、`state_revision`。
- `MemoryWrite`：写入前后 SHA-256 和 `byte_count`。
- `Breakpoint`、`Operation`、`WaitResult`、`OutputPage`、`TracePage`。

## 6. 标准动态逆向流程

### 6.1 检查能力

先调用 `agent.capabilities()`，根据返回值决定是否使用 trace 或 memory-change breakpoint：

```python
capabilities = agent.capabilities()
if not capabilities["debugger"]:
    raise RuntimeError("current DOSBox-X build has no debugger capability")

trace_enabled = capabilities["trace"]["cpu"] is True
memory_breakpoint_enabled = capabilities["breakpoints"]["memory_change"] is True
```

不要把 capability 缺失当成普通断点或空 trace；server 会返回 `CapabilityUnavailableError`。

### 6.2 在入口建立基线

`agent.start()` 成功后 session 应为 `stopped`，`stop_reason.kind` 应为 `startup`。此时保存：

- `CS:IP` 和 `DS:SI/SS:SP` 等段寄存器组合。
- 通用寄存器和 FLAGS。
- 入口附近的 code bytes。
- 关键数据区的初始 bytes 和 SHA-256。

示例：

```python
session = agent.start("GAME.COM", mount_path=workdir)
assert session.state == "stopped"
assert session.stop_reason is not None
assert session.stop_reason.kind == "startup"

regs = agent.get_registers(session.id)
entry = MemoryAddress.segmented(regs.segments["cs"], regs.instruction_pointer)
entry_bytes = agent.read_memory(session.id, entry, 64)
```

不要假设 `CS`、`DS` 相同，也不要把 segmented 地址拼成字符串。使用 `MemoryAddress.segmented()`、`.linear()` 或 `.physical()` 明确指定 address space。

### 6.3 设置断点并运行

执行断点使用稳定的 `breakpoint_id`，不使用底层 debugger 的列表索引：

```python
breakpoint = agent.create_execution_breakpoint(
    session.id,
    segment=regs.segments["cs"],
    offset="0x00001234",
)

operation = agent.continue_(session.id)
result = agent.wait(session.id, operation.id, timeout_ms=5000)
while result.running:
    result = agent.wait(session.id, operation.id, timeout_ms=5000)

assert result.session.stop_reason is not None
print(result.session.stop_reason.kind, result.session.stop_reason.address)
```

执行断点当前要求 `segmented` 地址。`once=True` 可创建命中后自动删除的一次性断点：

```python
temporary = agent.create_execution_breakpoint(
    session.id, regs.segments["cs"], "0x00001400", once=True
)
```

### 6.4 读取寄存器和内存

寄存器和内存观察只能在 `stopped` 状态进行。运行时调用会抛出 `TargetRunningError`。

```python
regs = agent.get_registers(session.id)

stack = agent.read_memory(
    session.id,
    MemoryAddress.segmented(regs.segments["ss"], regs.general["esp"]),
    32,
)

linear_page = agent.read_memory(
    session.id,
    MemoryAddress.linear("0x00001000"),
    256,
)

physical = agent.read_memory(
    session.id,
    MemoryAddress.physical("0x000A0000"),
    64,
)
```

注意：`regs.general["esp"]` 是固定宽度十六进制字符串，适合直接传给 `MemoryAddress.segmented()`。如果地址未映射、selector 无效、超过 segment limit 或 page 不存在，client 会抛出 `AddressNotMappedError`；错误对象的 `data` 中包含失败地址和底层原因。

### 6.5 单步进入与越过

```python
stopped, after_step = agent.step(session.id, mode="into")
print(stopped.stop_reason.kind, after_step.instruction_pointer)

stopped, after_over = agent.step(session.id, mode="over")
```

`into` 进入当前指令的执行路径；`over` 使用 debugger 的现有 step-over 语义越过 call、interrupt 或重复指令的目标。每次返回都包含新的 register snapshot，不需要再次调用 `get_registers`，但可以再读内存验证副作用。

### 6.6 观察内存变化

优先使用已知代码位置的 execution breakpoint 和前后内存快照。heavy-debug build 还可以使用 memory-change breakpoint：

```python
if memory_breakpoint_enabled:
    watch = agent.create_breakpoint(
        session.id,
        "memory_change",
        MemoryAddress.segmented(regs.segments["ds"], "0x00000200"),
    )
```

不支持 memory-change breakpoint 时，必须改变分析策略，不能自动降级为 execution breakpoint。

### 6.7 修改 guest memory

写入前先读取并保留 SHA-256，然后用 `expected_sha256` 做乐观并发保护：

```python
address = MemoryAddress.segmented(regs.segments["ds"], "0x00000200")
before = agent.read_memory(session.id, address, 4)

written = agent.write_memory(
    session.id,
    address,
    b"\x90\x90\x90\x90",
    expected_sha256=before.sha256,
)
print(written.before_sha256, written.after_sha256)
```

如果目标在读取和写入之间发生变化，server 返回 `MemoryPreconditionFailedError`，本次写入不会发生。写入超时后不要自动重试；如果要由 Agent 明确重试，复用同一个 `request_id` 并确认请求 payload 完全相同。

### 6.8 键盘输入

`input.keyboard` 把按键事件排入模拟的键盘控制器，和用户在键盘上按键一样：目标通过 INT 9、端口 `0x60` 或 BIOS 键盘缓冲区收到 set 1 scancode。先检查 `capabilities["input"]["keyboard"]`。

```python
if capabilities.get("input", {}).get("keyboard"):
    agent.send_keys(session.id, [
        {"key": "f1"},                                   # tap: press，50 ms 后 release
        {"key": "lctrl", "action": "press", "delay_ms": 100},
        {"key": "c", "action": "tap", "hold_ms": 20},
        {"key": "lctrl", "action": "release"},
    ])
    agent.type_text(session.id, "dir\n")                 # 美式布局 ASCII 文本
    operation = agent.continue_(session.id)
```

- 每个事件：`key`（键名），`action=press|release|tap`（默认 `tap`），`delay_ms`（相对上一个事件的等待，默认 0），`hold_ms`（仅 `tap`，默认 50）。`delay_ms` 和 `hold_ms` 为 0 到 60000 的整数，每个请求最多 1024 个事件。
- 时间是模拟时间（PIC 事件），不是主机时间：目标停住时事件不会触发，`execution.continue` 后才依次送达。结果中的 `scheduled_ms` 是最后一个事件相对请求执行时的偏移。两个请求的事件都从各自执行的时刻算起，会交错；需要先后顺序时放进同一个请求，或者等前一批送完。
- 尚未送达的事件不属于 guest 状态：save state 不保存它们，保存状态前先等事件送完。
- 键名：`a`-`z`、`0`-`9`、`f1`-`f12`、`esc`、`tab`、`backspace`、`enter`、`space`、`lshift`、`rshift`、`lctrl`、`rctrl`、`lalt`、`ralt`、`capslock`、`numlock`、`scrolllock`、`grave`、`minus`、`equals`、`backslash`、`lbracket`、`rbracket`、`semicolon`、`quote`、`comma`、`period`、`slash`、`lessthan`、`printscreen`、`pause`、`insert`、`delete`、`home`、`end`、`pageup`、`pagedown`、`left`、`right`、`up`、`down`、`kp0`-`kp9`、`kpdivide`、`kpmultiply`、`kpminus`、`kpplus`、`kpenter`、`kpperiod`、`lwindows`、`rwindows`、`menu`。未知键名返回 invalid params，整个请求不排入任何事件。

### 6.9 鼠标输入

`input.mouse` 以同样的方式（模拟时间）排入鼠标事件，经由模拟的鼠标驱动（INT 33h）、PS/2 鼠标（INT 15h/AUX）和串口鼠标送达。先检查 `capabilities["input"]["mouse"]`。

```python
agent.send_mouse(session.id, [
    {"action": "move", "dx": 40, "dy": -16},              # 相对移动，单位 mickey
    {"action": "click", "button": "left", "delay_ms": 100},
    {"action": "press", "button": "right", "delay_ms": 100},
    {"action": "move", "dx": 8, "dy": 0, "delay_ms": 20},  # 按住右键拖动
    {"action": "release", "button": "right", "delay_ms": 20},
])
```

- `move`：`dx`、`dy` 为 -32768 到 32767 的整数（mickey）。INT 33h 光标按驱动的 mickey/像素比例移动并限制在其范围内；运动计数器（INT 33h 0Bh、事件处理程序的 SI/DI）照常累计。
- `press`、`release`、`click`：`button=left|right|middle`（默认 `left`）；`click` 是 press 加 `hold_ms`（默认 50）后的 release。`delay_ms`、`hold_ms` 规则与键盘相同，每个请求最多 1024 个事件。
- 不依赖主机光标或窗口：headless 运行也可用。agent 第一次移动鼠标后，运动计数器按“已捕获鼠标”报告相对运动。

### 6.10 保存和加载整机状态

`state.save` 和 `state.load` 在目标停住时把整台模拟机器保存为 DOSBox-X `.sav` 文件，或用它替换当前机器（与 debugger 的 `SAVESTATE`/`LOADSTATE` 相同）。先检查 `capabilities["machine_state"]`。

```python
path = agent.save_state(session.id, "entry.sav")   # 写入 dosbox_workdir/entry.sav
...
agent.load_state(session.id, "entry.sav")          # 回到保存时的机器，state_revision 加一
```

- `name` 只能是 `dosbox_workdir` 中的文件名：以 `.sav` 结尾，只含字母、数字、`-`、`_`、`.`，不能包含路径。结果中的 `path` 是完整路径。
- 用于可重复的运行：加载同一个状态后，以固定 cycles（`cycles=fixed N`）运行、在相同的模拟时间排入相同的输入，每次都执行相同的指令。尚未送达的输入事件不在状态里，加载后重新排入。
- CMOS 实时时钟现在也保存在状态里（可选组件 `CMOS_Clock`，旧状态仍可加载），所以读取时间的程序每次加载后看到相同的时间。

### 6.11 中断 breakpoint

`kind=interrupt` 在软件中断（`INT n`）执行之前停住，CS:EIP 指向 `INT` 指令本身，寄存器仍是调用者的参数。实模式、V86 和保护模式都适用，所以可以记录 DOS（INT 21h）和 DPMI（INT 31h）调用，包括 DOS extender 下保护模式程序发出的调用。先检查 `capabilities["breakpoints"]["interrupt"]`。

```python
dos = agent.create_interrupt_breakpoint(session.id, 0x21)                 # 所有 INT 21h
alloc = agent.create_interrupt_breakpoint(session.id, 0x31, ah=0x05, al=0x01)  # 只在 AX=0501h 时
```

- 参数：`interrupt`（0–255），可选 `ah`、`al`（0–255，缺省为任意值），可选 `once`。结果和 `breakpoints.list` 中用 `interrupt`、`ah`、`al`（任意值为 `null`）代替 `address`；停止原因中没有 `address`。
- 继续执行时先执行该 `INT` 指令本身，不会在同一位置再次停住。
- 和其他 breakpoint 一样需要 normal core；dynamic core 不检查中断 breakpoint。

### 6.12 截取视频状态

`video.capture` 在目标停住时返回把显存变成画面所需的全部状态：CRTC（00h–18h）、sequencer（00h–04h）、graphics controller（00h–08h）、attribute controller（00h–14h）寄存器，DAC 调色板（256 × RGB，`dac_bits` 位）和一段原始显存。先检查 `capabilities["video"]["capture"]`。

```python
video = agent.capture_video(session.id)                 # 默认显存 0 起 256 KB
part = agent.capture_video(session.id, offset=0x10000, length=0x1000)
```

- 参数：可选 `offset`、`length`（最多 4 MB）。结果：`mode`、`mode_name`、`width`、`height`、`display_start`、`scan_len`、`chained`、`misc_output`、`dac_bits`、`dac_pel_mask`、`memory_size`、`memory_offset`，以及 base64 字段 `crtc_base64`、`seq_base64`、`gfx_base64`、`attr_base64`、`dac_rgb_base64`、`memory_base64`（Python client 解码为 bytes）。
- 显存是 DOSBox-X 内部的排列：四个 plane 交错存放，第 `4*a+p` 字节是 plane `p` 的地址 `a`。客户端按 CRTC 的扫描规则（起始地址、offset、byte/word/doubleword 模式）还原画面。
- 不需要运行一帧，也不依赖窗口，headless 模式下同样可用。

### 6.13 修改寄存器

`state.set_registers` 在目标停住时写寄存器，返回写后的完整寄存器快照（格式同 `state.get_registers`），`state_revision` 加一。先检查 `capabilities["registers"]["write"]`。

```python
regs = agent.set_registers(session.id, {"eax": 0x1234, "eip": "0x00000100"})
agent.set_registers(session.id, {"cs": 0x0820, "eip": 0x0100})   # 跳到 0820:0100
```

- 名称：`eax`–`esp`、`eip`（或 `instruction_pointer`）、`eflags`（或 `flags`）、`cs`、`ds`、`es`、`fs`、`gs`、`ss`，大小写不限。值为 JSON 无符号整数或 `0x` 十六进制字符串（最多 32 位；段寄存器最多 16 位）。
- 全部成功或全部不变：保护模式下段寄存器按描述符加载（`ds`/`es`/`fs`/`gs`/`ss` 走 `CPU_SetSegGeneral` 的检查；`cs` 必须是存在的代码段，RPL 等于当前 CPL），任一 selector 加载失败则所有寄存器恢复原值并返回错误，不触发 guest 异常。
- `eflags` 按 `FMASK_ALL` 写入（不改 VM、RF）。改 `cs`/`eip` 后下一次继续或单步从新地址开始。

## 7. Trace 和 debugger 输出

### 7.1 CPU trace

CPU trace 需要 `C_HEAVY_DEBUG=1`。trace 是 session-local 的结构化数据，不依赖 `LOGCPU.TXT`：

```python
if capabilities["trace"]["cpu"]:
    agent.start_trace(session.id, detail="normal", instruction_count=200)

    operation = agent.continue_(session.id)
    stopped = agent.wait(session.id, operation.id, timeout_ms=10000)
    while stopped.running:
        stopped = agent.wait(session.id, operation.id, timeout_ms=10000)

    cursor = None
    while True:
        page = agent.read_trace(session.id, cursor, limit=50)
        for event in page.events:
            print(event.sequence, event.address, event.instruction, event.register_changes)
        if page.next_cursor is None:
            break
        cursor = page.next_cursor

    agent.stop_trace(session.id)
```

`trace.read` 的 `cursor` 初始为 `None`，下一页使用上一次返回的 `next_cursor`。不要在 cursor 过期后从头拼接；应重新建立 trace 分析窗口。`instruction_count` 受配置的 `max_trace_events` 限制。

### 7.2 Debugger 输出

正式 API 不需要解析 debugger 文本。需要诊断时只能执行当前 adapter allowlist 中的只读命令：`HELP`、`CPU`、`PIC`。

```python
diagnostic = agent.execute_command(session.id, "CPU")
if diagnostic.accepted:
    print(diagnostic.raw_output)
```

输出记录来自 session-local ring buffer，可用 cursor 分页：

```python
cursor = None
while True:
    page = agent.read_output(session.id, cursor, limit=100)
    for record in page.records:
        print(record.sequence, record.source, record.message)
    if page.next_cursor is None:
        break
    cursor = page.next_cursor
```

`RUN`、`SM`、`SR`、`BP*`、`LOG*` 等会改变调试状态或 collector 状态的命令不属于稳定诊断 API，server 会拒绝它们。请使用对应的结构化 RPC 方法。

## 8. 会话状态和等待规则

| 状态 | Agent 可以做什么 |
| --- | --- |
| `starting` | 查询 `session.status`、读取输出；等待 `session.start` 完成。 |
| `stopped` | 读取/写入 memory、读取 registers、断点管理、continue、pause、step、trace 操作。 |
| `running` | `session.status`、`execution.pause`、`execution.wait`、`debug.output.read`。其他状态观察和修改请求返回 `TARGET_RUNNING`。 |
| `exited` | 查询最终状态、读取最后 stop reason、重复 stop；不能读取 guest registers/memory。 |
| `failed` | 查询状态、读取输出、执行 stop 清理；不要继续调用 target 操作。 |

每次成功响应都带 `state_revision`。Agent 应保存最后一次 revision，在断点命中、单步、memory.write 或断点集合变化后更新自己的观察缓存。旧 revision 的内存快照不能直接当成当前状态。

`execution.wait` 的超时不是失败：

```python
result = agent.wait(session.id, operation.id, timeout_ms=100)
if result.running:
    # 目标仍在运行；继续使用同一个 operation_id 轮询或先 pause。
    ...
```

不要把 `running=true` 当成程序退出，也不要为“确认停止”创建新的 continue 请求。

目标程序自己结束时（例如 INT 21h/4Ch 或 INT 20h），session 进入 `exited`，`last_stop.kind` 为 `program_exit`，正在等待的 operation 也以 `program_exit` 完成；这与 `session.stop` 结束目标时的结果相同。目标结束时，该 session 的断点和 CPU trace 也随之结束，不会影响 DOS shell 或下一个 session；已收集的 trace 事件仍可读取。

如果目标启动了子程序（例如启动器、安装程序或菜单，包括通过内置 COMMAND.COM 的 `COMMAND /C`），`session.stop` 会从最内层程序开始逐层结束，直到目标本身。内置 COMMAND.COM 以 native 代码运行，因此会先结束它启动的程序，等它自行返回后再结束外层程序。

## 9. 错误处理和重试

Python client 会把 RPC business error 映射为 typed exception：

```python
from dosbox_agent import (
    AddressNotMappedError,
    AgentConnectionError,
    CapabilityUnavailableError,
    MemoryPreconditionFailedError,
    TargetRunningError,
)

try:
    registers = agent.get_registers(session.id)
except TargetRunningError:
    # 先 pause 或 wait，不要读取不一致状态。
    ...
except AddressNotMappedError as error:
    print(error.data)
except MemoryPreconditionFailedError:
    # 重新 read，确认目标状态后再决定是否写入。
    ...
except CapabilityUnavailableError:
    # 改用 capability 已声明支持的分析方法。
    ...
except AgentConnectionError:
    # 进程或 named pipe 已不可用；不要重发有副作用请求。
    ...
```

重要错误：

| reason | Agent 行为 |
| --- | --- |
| `SESSION_BUSY` | 当前进程已有 active session；先 stop 并 wait，或创建新的 DOSBox-X 进程。 |
| `SESSION_NOT_FOUND` | 丢弃本地 session 引用，不能继续使用旧 operation。 |
| `TARGET_RUNNING` | 先 pause 或等待停止。 |
| `TARGET_NOT_STOPPED` / `TARGET_EXITED` | 修正状态机，不要重试相同请求。 |
| `CAPABILITY_UNAVAILABLE` | 读取 capabilities，选择其他策略。 |
| `ADDRESS_NOT_MAPPED` | 检查 address space、segment、offset 和 CPU mode。 |
| `MEMORY_PRECONDITION_FAILED` | 重新读取并重新判断，不能盲写。 |
| `REQUEST_TOO_LARGE` | 减小 memory/trace/page 请求；server 不截断。 |
| `OPERATION_TIMEOUT` | 对 start 或 adapter 操作记录失败/不确定状态；不要自动重复有副作用调用。 |
| `CURSOR_EXPIRED` | 丢弃旧 cursor，重新开始一个明确的新读取窗口。 |
| `REQUEST_ID_CONFLICT` | 同一 request id 被用于不同 payload；生成新的逻辑请求 id。 |
| `RESTART_REQUIRED` | 上一个 session 的 `session.stop` 无法结束目标程序（例如当前 PSP 无法沿父 PSP 追溯到 DOS shell，或程序在超时前没有结束），DOSBox-X 已无法启动新目标。结束并重新启动 DOSBox-X 进程。 |

server 会缓存 session 生命周期内最近完成的请求结果。只有 Agent 明确确认“同一个逻辑请求、同一个 payload”时，才可以用相同 `request_id` 重试。Python client 不会自动重试写内存、断点、单步、原始命令或其他有副作用调用。

## 10. 非 Python Agent 的最小 JSON-RPC 调用

传输是 UTF-8 JSON Lines，一行一个 request，一行一个 response。下面是入口启动请求：

```json
{"jsonrpc":"2.0","id":"start-1","method":"session.start","params":{"target":{"command":"GAME.COM","arguments":[]},"mounts":[{"drive":"C","host_path":"D:/workspace/reverse/game-01"}],"break_at":"entry"}}
```

入口成功响应的核心字段：

```json
{
  "jsonrpc": "2.0",
  "id": "start-1",
  "result": {
    "session_id": "ses-1",
    "state": "stopped",
    "state_revision": 1,
    "stop_reason": {
      "kind": "startup",
      "address": {
        "space": "segmented",
        "segment": "0x0812",
        "offset": "0x00000100"
      }
    }
  }
}
```

读取寄存器：

```json
{"jsonrpc":"2.0","id":"regs-1","method":"state.get_registers","params":{"session_id":"ses-1"}}
```

读取内存：

```json
{"jsonrpc":"2.0","id":"mem-1","method":"memory.read","params":{"session_id":"ses-1","address":{"space":"segmented","segment":"0x0812","offset":"0x00000100"},"length":16}}
```

## 11. 结束分析

正常结束必须停止 session 并等待终态。当前 server 的终止 deadline 使用配置中的 `request_timeout_ms`；`graceful_timeout_ms` 会被 client 发送，但目前不改变 server 的终止 deadline，因此不要依赖它延长等待：

```python
stop_operation = agent.stop(session.id, graceful_timeout_ms=5000)
result = agent.wait(session.id, stop_operation.id, timeout_ms=5000)
while result.running:
    result = agent.wait(session.id, stop_operation.id, timeout_ms=5000)

assert result.session.state == "exited"
```

无论分析成功还是异常，都应在 `finally` 中：

1. 对仍存在的 session 执行 stop/wait。
2. 关闭 `AgentClient`。
3. 回收 DOSBox-X 进程。
4. 为下一次分析使用新的 endpoint 或确认上一次进程已经完全退出。

不要复用上一次运行产生的 `LOGCPU.TXT`、`MEMDUMP.*`、trace 文件或未清理的 runtime 目录来推断本次分析结果。

## 12. 推荐的 Agent 分析策略

一个稳定的逆向 Agent 可以按以下顺序工作：

1. 创建干净 runtime，复制目标和输入数据。
2. 启动 DOSBox-X，调用 `agent.capabilities`。
3. `session.start` 停在入口，保存寄存器、入口 code bytes 和关键内存 SHA-256。
4. 根据静态分析或前一轮动态结果设置少量 execution breakpoint。
5. `continue_` + `wait` 到断点，记录 stop reason、register snapshot 和 `state_revision`。
6. 围绕当前 `CS:IP`、栈和数据段读取小范围内存，不要一次读取整个 guest memory。
7. 对可疑指令使用 `step("into")` 或 `step("over")`，每一步只做必要的观察。
8. 需要批量指令历史时，在 heavy-debug build 中使用 session-local CPU trace。
9. 需要验证 patch 时使用 `read -> expected_sha256 -> write -> read` 闭环。
10. 每轮实验结束后 stop/wait，保存结构化结果，再清理进程和 runtime。

这样可以把“静态假设”和“动态证据”绑定到明确的地址、寄存器、内存 hash、断点 id、trace sequence 和 state revision，而不是依赖窗口截图或文本日志。

## 13. 相关文件和验收命令

- 协议契约：[rpc.md](rpc.md)
- 开发和验收规范：[rpc-development.md](rpc-development.md)
- Python client：`client/python/dosbox_agent/`
- Python E2E：`client/python/tests/test_e2e.py`
- 测试配置：`tests/agent/agent-test.env`
- 测试夹具：`tests/agent/fixtures/`

开发者可用以下命令验证 client 和完整闭环：

```powershell
py -m unittest discover -s client\python\tests -t client\python -v
py client\python\tests\test_e2e.py --config tests\agent\agent-test.env
```

测试配置使用 `profile=test` 和仓库 runtime；生产 Agent 不应直接复用它，而应创建绝对路径的 `profile=production` 配置。
