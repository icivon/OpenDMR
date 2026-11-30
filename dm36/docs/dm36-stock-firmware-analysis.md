<!-- Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM -->
<!-- DM36 adaptation by BG2LNY -->

# DM36 原厂固件分析结果（供后续人工修复 Bug 参考）

> 来源：`C:\Users\Administrator\Desktop\36\dm36-program-20261125-1933.bin`（1 MB 程序 Flash）
> 与 `dm36-data-20261125-1940.bin`（16 MB 数据 Flash），版本串 `DM36.NRFB.01.026`（偏移 `0xB0FBC`）。
>
> 本文只保留**从原厂固件直接提取的事实**和**可复现的分析方法**。移植代码里的应用结果见 `dm36-porting.md`
> 第 10.3 / 10.6 / 10.7 / 10.8 节；本文是它们的原始证据与地址索引，供后续人工核对、继续排查用。
>
> 分析日期：2026-11-26。

---

## 1. 分析方法（可复现）

### 1.1 反汇编

```powershell
cd e:\peng\OpenDMR
& toolchain\MinGW\csky-elf-noneabiv2-tools\bin\csky-elf-noneabiv2-objdump.exe `
  -D -b binary -m csky --adjust-vma=0x03000000 `
  'C:\Users\Administrator\Desktop\36\dm36-program-20261125-1933.bin' > stock.dis
```

- `--adjust-vma=0x03000000`：程序 Flash 的 XIP 基址；**文件偏移 = VMA - 0x03000000**。
- 例：VMA `0x0300ed96` 的字节在文件 `0xed96`。
- objdump 输出的 4 字节指令字段是**16 位半字交换**的（如显示 `51ffffe3`，实际字 `0xe3ffff51`），阅读操作数以反汇编文本为准。
- 分支目标显示偶尔丢高位（如 `bsr 0x2c3d8` 实为 `0x302c3d8`），必要时按字节自行核算。
- PowerShell 重定向生成 UTF-16 文本；Python 读取时用 `encoding='utf-16'`。

### 1.2 提取 FD6818 寄存器写入

原厂所有 FD6818 写寄存器都经过**同一个函数**（objdump 标号 `0x2c3d8`，VMA `0x302c3d8`），调用约定是
`r0 = 寄存器号, r1 = 16 位值`。扫描模式：

```
movi r0, <reg>
movi r1, <value>        # 有些后面紧跟 lsli r1, r1, N，实际值 = value << N
bsr  <write_fn>
```

找到 231 处直接调用，寄存器范围 `0x00..0x7E`。完整列表（231 行，含 VMA）在
`dm36/docs/dm36-stock-fd6818-writes.md`。**注意带 `lsli` 的值**：`0x10<<2`、`0x14<<2`、`0x28<<4`、
`0x29<<8`、`0x2A<<7`，表里已标注。

### 1.3 定位字符串引用

字符串在固件里以 ASCII 存放（文件偏移 = VMA - `0x03000000`）。代码通过 `lrw rX, <literal>` 从字面量池
加载字符串地址；因此先 `struct.pack('<I', VMA_of_string)` 在 bin 里找到池项，再在反汇编里找引用该池
地址的 `lrw`。AT 命令字符串即这样定位（见第 4 节）。

---

## 2. FD6818B（BK4829, ID 0x4829）初始化表

代码位置：VMA `0x0300ed96`（`push r15` 后是一串 `movi r0/r1; bsr 0x2c3d8`）。复位序列与其他
BK4819/BK4829 一致：`0x00=0x8000` 再 `0x00=0x0000`。**原厂从不读 `0x00` 判断型号**——复位后直接写表。

按写入顺序还原的实际值（`lsli` 已算入）：

| reg | 值 | reg | 值 | reg | 值 |
|---|---|---|---|---|---|
| 0x00 | 0x8000 → 0x0000 | 0x19 | 0x1041 | 0x48 | 0xB386 |
| 0x37 | 0x9D1F | 0x1C | 0x0422 | 0x49 | 0x2A32 |
| 0x13 | 0x03DF | 0x1D | 0x2AAB | 0x4A | 0x5430 |
| 0x12 | 0x03DB | 0x1E | 0x4C58 | 0x4D | 0xA015 |
| 0x11 | 0x033A | 0x1F | 0x165A | 0x4F | 0x2A28 |
| 0x10 | 0x0318 (0xC6<<2) | 0x25 | 0x6DBA | 0x53 | 0x2028 |
| 0x14 | 0x0210 (0x84<<2) | 0x28 | 0x0A40 (0xA4<<4) | 0x73 | 0x6681 |
| 0x2C | 0x0022 | 0x29 | 0xAA00 (0xAA<<8) | 0x77 | 0x88EF |
| 0x2F | 0x9890 | 0x2A | 0x6600 (0xCC<<7) | 0x7B | 0x73DC |
| 0x3A | 0x9A7C | 0x3E | 0x94C6 | 0x7E | 0x303E |
| 0x3F | 0x07FE | 0x40 | 0x34F0 | 0x46 | 0x6050 |
| 0x4C | 0xE520 | 0x4E | 0x1F10 | 0x36 | 0x003F |

之后是 16 个 `0x09` 校准寄存器（`0x006F / 0x106B / 0x2067 / 0x3062 / 0x4050 / 0x5047 / 0x603A /
0x702C / 0x8041 / 0x9037 / 0xA025 / 0xB017 / 0xC0E4 / 0xD0CB / 0xE0B5 / 0xF09F`），与 OpenDMR 现有表一致。

### 2.1 与 OpenDMR `init_settings_b` 的重大差异（收发失败根因）

OpenDMR 先前用的是 UV-K1/K5v3 的 BK4829 表，PLL/VCO 与原机不同：

| reg | 原厂 DM36 | OpenDMR（旧） | 备注 |
|---|---|---|---|
| 0x1C | 0x0422 | 0x07C0 | PLL |
| 0x1D | 0x2AAB | 0xE555 | PLL/VCO |
| 0x1F | 0x165A | 0xC65A | VCO 偏置，bit15 不同 |
| 0x25 | 0x6DBA | 0xC1BA | 电荷泵 |
| 0x28 | 0x0A40 | 0x0B40 | — |
| 0x2C | 0x0022 | 0x1822 | — |
| 0x2F | 0x9890 | 未写 | 音频路由 |
| 0x46 | 0x6050 | 0x600A | 音频 |
| 0x48 | 0xB386 | 0x33EF / 0xBBBF | AGC/音量 |
| 0x49 | 0x2A32 | 0x2AB2 | AGC 阈值 |
| 0x4E | 0x1F10 | 0x4708 | — |
| 0x4F | 0x2A28 | 0x302F | — |
| 0x73 | 0x6681 | 未写 | AFC |
| 0x7E | 0x303E | 0x302E | AGC 模式 |

结论：PLL/VCO 写错⇒频率合成器不锁定⇒完全无法收发。**已经在 DM36 自己的驱动 `src/board/dm36/trx_dm36.c` 用原厂
`init_settings[]` 修正并强制选用（不依赖读 ID）**；若实测仍有明显频偏/不锁定，首先核对本表。

### 2.2 模式切换表（仍待实机核对）

| 用途 | VMA | 关键写入 |
|---|---|---|
| DMR 接收 | `0x0300f26e` | `0x43=0x0048`, `0x47=0x6740→0x6943`, `0x4A=0x5450→0x5430`, `0x13=0x03ff/0x03df`, `0x48=0xB2F5`, `0x7E=0xB03F`, `0x2B=0x00e0/0x00c0`, `0x28=0x00a4` |
| 发射 | `0x0306a0c6` | `0x50=0x3B20`（FM）/ `0xBB20`（DMR）, `0x30=0xC3FA`→`0xC1FE`, `0x47=0x6040`, `0x2B=0x0005`, `0x58=0x3C03`, `0x53=0x2028`, `0x70=0xE0E0` |
| 带宽 | `0x0300e87a` | `0x43=0x3048 / 0x3028 / 0x205C / 0x2028` |
| 尾音 | `0x0300e988` | `0x07=0x046F`；`0x52=0x828F / 0xA28F / 0xC28F / 0xE28F`，结束 `0x028F` |
| 音频模式切换 | `0x0300e282` | `0x2E=0x8608 ↔ 0x9608`, `0x2F=0x1890 ↔ 0x9890`（配合 `bsr 0x300e120` 的模式号 1/2/3/0） |
| 静音/AF 输出 | `0x0300e93a` | `0x47=0x6943` 配 `0x7E=0x3006`；`0x47=0x6042` 配 `0x7E=0x302E` |

注意：共享驱动的 `dmr_settings` 用 `0x43=0x4048 / 0x47=0x0140 / 0x7E=0x303F`，与原厂 DMR 表不同；
DM36 分支已按原厂值建 `dmr_settings[]`（`src/board/dm36/trx_dm36.c`），但**这些值是否最佳仍需实机听/解码验证**。

### 2.3 已应用的修复（避免重复排查）

- `src/board/dm36/trx_dm36.c`：DM36 专属 FD6818B 驱动（上游 `trx_driver_t` 接口，独立文件），含原厂 init/post-init/FM/DMR 表；
  DM36 构建下强制选用该驱动、不依赖读 ID、DMR 带宽 `0x0048`；DM36 构建时由 Makefile 替换共享的 `trx_fd6818.c` / `trx_fd6818b.c`。
- `dm36/docs/dm36-porting.md` 第 10.7 节记录了差异表与编译结果，第 10.10 节记录了迁移到上游收发驱动层的过程。

---

## 3. 按键音“破音”相关（第 10.6 节证据）

- 原厂固件同样使用 HR_C7000 提示音 FIFO `0x16000980`（字符串/代码在 `0x0300d47c`、`0x03021184`、
  `0x03021378`、`0x03021f06`），说明提示音通道选择本身没问题。
- 原厂提示音启动时：清 FM 音频位（`bsr 0x300c2dc`, r0=0）、置提示音位（`bsr 0x301d520`, r0=1），
  与 OpenDMR `modem_beep()` 一致。
- 原厂音频模式切换会成对写 FD6818 `0x2E/0x2F`（见 2.2），OpenDMR 原先未覆盖；DM36 的 FD6818B AF 输出
  未被静音，与基带提示音叠加⇒破音。
- 已修：通过 `board.h` / `board_dm36.h` 的 `BOARD_BEEP_PATH_AF_OUT` 钩子，`radio_beep_path()` 在 DM36 下静音
  FD6818 AF；`BOARD_AMP_START_MS` 把 `AMP_START_MS` 从 75 ms 提到 120 ms（DM36 功放启动更慢）。
  DM32 构建中两个钩子为默认空/75 ms，共享源文件只有一行钩子调用。

---

## 4. 蓝牙模块（LytLink）—— 外接 AT 命令模块

### 4.1 重要结论

- 固件里**没有独立蓝牙芯片型号串**；模块品牌/协议名为 **LytLink**：
  - 菜单项字符串：`0x0BFC50 "LytLink"`、`0x0C11B4 "LytLink Ver:"`、`0x0C1518 "LytLink Not Open!"`
  - 确切芯片型号需看模块丝印或 `AT+VER?` 的 `VER:` 响应。
- 这是**外接蓝牙 PTT/音频模块**，通过 UART AT 命令控制；不是 HR_C7000 内置。

### 4.2 硬件接口（已从代码确认）

- **UART2 @ `0x14090000`，115200 8N1**。
  - 字节发送函数 VMA `0x03061a2c`：`movih r2, 5129`（=`0x1409`），轮询 `USR(r2+0x7c) & 2`，写 `THR(r3+0)`。
  - UART2 初始化 VMA `0x301c990`：分频 `(clock_apb>>4)/115200`（立即数 `225<<9`）。
  - 原厂没有注册 UART2 中断（同 OpenDMR 现实现：轮询接收）。
- 模块电源/复位相关：初始化 VMA `0x030619ec` 附近按状态控制 GPIO `350`(`175<<1`) 与 `48`；
  具体脚位未实测确认，暂未改 `board_dm36.h`。

### 4.3 AT 命令集（字符串 `0x0BA948`–`0x0BAB90`）

| 类别 | 命令（发→模块） | 响应/主动上报（模块→机） |
|---|---|---|
| 版本/就绪 | `AT+VER?`, `AT+AUTOCONN?` | `VER:`, `READY` |
| 配对/连接 | `AT+LENAME=`/`?`, `AT+PIN=`/`?`, `AT+DNAME?`, `AT+CONN=<addr>`, `AT+DISC=<addr>`, `AT+SCAN=1/2`, `AT+LESCAN=1/2`, `AT+LEDISC=<addr>` | `LENAME:`, `PIN:`, `SCAN:001122334455`, `CONN`, `DISC`, `HOSTDEVICE` |
| 音频 | `AT+AGHF=0/1`（HFP 开关）, `AT+MICEN=0/1`, `AT+SPKEN=0/1`, `AT+AUDIO=0/1`, `AT+MICGAIN=15`, `AT+SPKGAIN=25` | `HFREQ` |
| PTT | — | `PTTKEY`, `PTTBATT`, `3900mV`/`3800mV`/`3700mV`/`3500mV`/`3300mV` |
| 写频/透传 | `AT+DATA=00,<n>`, `AT+ADATA=01,<n>` | `+DATA:00`, `+ADATA:00`, `ADATA`, `DATA` |

其他相关代码位置：AT 命令组装 `0x03062764`（如 `AT+CONN=`/`AT+LENAME=`/`AT+PIN=`），
命令解析/状态 `0x03061a44`，任务入口附近 `0x03061b50`，字符串表 `0x030ba948` 起。

### 4.4 已实现与待办

已实现（全部集中在 `src/board/dm36/`，DM36 构建才编译，DM32 不收集）：
- `src/board/dm36/uart2_dm36.c/.h`：`uart2_init/uart2_write/uart2_read`
- `src/board/dm36/bluetooth.c/.h`：启动发 `AT+VER?`/`AT+AUTOCONN?`，解析 `CONN/DISC`，
  `bluetooth_audio()` 与 `bluetooth_write_data()` 接口
- `bluetooth_start()` 在 DM36 独立的 `trx_dm36.c` 中调用，共享 `main.c` 与上游完全一致

**待人工/实机**：
1. 音频：模块模拟音频脚与音频开关/功放的 GPIO 路由尚未接入；现只完成模块的 HFP/SPK/MIC 控制命令。
2. 写频：`+DATA:` / `+ADATA:` 帧已接到 `cable_link` 的 CPS 通道，CPS 回复按请求来源与通道回送；待实机验证。
3. 抓 UART2（115200）看 `AT+VER?`→`VER:` 响应，获取模块固件版本/型号。

---

## 5. 校准数据（数据 Flash，第 10.3 节证据）

- 原厂校准扇区 `0xA2000`（末字节 `0x02`，`0x300`/`0x328` BCD 频点有效）。
- OpenDMR 校准副本 `0x710000` 在该备份中全 `0xFF`，首次启动复制；`factory_cal.c` 搜索规则直接命中。
- 关键字段原厂值：`TX adjust=113`, `UHF bias=80 78 71 69 66`, `RX adjust=497`,
  `rx_levels=6/36`, UHF 频点 `400/417.5/435.5/452.5/470`, VHF `136/145.5/155.5/164.5/174`。
- `0x604b` 处 OpenDMR settings 区全 `0xFF`，无历史设置；`beep_volume_divider` 走默认 4。

---

## 6. 仍未解决 / 建议的下一步

| 项 | 状态 | 下一步 |
|---|---|---|
| FD6818 软 SPI dump | 未采集 | `fdr 0x00` 应读到 `0x4829`；否则查 `SCL=0x07/SDA=0x08/SCN=0x18` 与 mux |
| FM/DMR 收发 | 待定性 | 刷入含原厂表的固件，另一台电台定性收发；失败先对 `dm36/docs/dm36-stock-fd6818-writes.md` 核寄存器 |
| PA/LNA/音频开关脚 | 未最终确认 | `mr` 读 GPIO 变化；当前沿用 DM32 宏 |
| SK1/SK2 短/长按无反应 | 根因已定位，待实机确认引脚 | 见第 8 节：原厂按键扫描证据 + `dm36/tools/debug/dm36_keyscan.py` 实测 |
| PTT 有界面无 RF | 未解决 | 先确认 FD6818B 表已生效，再查 `radio_tx.c` PA 脚与 `fd6818_transmit()` |
| 蓝牙音频/写频端到端 | 基础链路已建 | 见 4.4 三项；抓 UART2 与确认音频开关 GPIO |
| 按键音破音 | 已修，待实机 | 刷固件确认；仍破音则查 `0x2E/0x2F` 与功放启动时间 |

---

## 7. 文件索引

| 文件 | 内容 |
|---|---|
| `dm36/docs/dm36-porting.md` | 移植流程与实测结果（10.3 校准、10.6 按键音、10.7 FD6818B、10.8 蓝牙） |
| `dm36/docs/dm36-stock-fd6818-writes.md` | 原厂 231 条 FD6818 寄存器写入完整列表（VMA/reg/value） |
| `docs/fd6818-registers.md` | BK4819/BK4829 寄存器含义参考 |
| `src/board/dm36/trx_dm36.c` | 已应用的 DM36 专属寄存器表（上游收发驱动层上的独立驱动） |
| `src/board/dm36/bluetooth.c` | 已实现的 LytLink AT 命令框架 |
| `src/board/dm36/uart2_dm36.c/.h` | DM36 专属 UART2 蓝牙链路驱动 |
| `dm36/tools/debug/dm36_keyscan.py` | SK1/SK2/PTT 按键分层诊断（固件位 + 原始 GPIO） |

---

## 8. SK1 / SK2 无反应：原厂按键扫描证据与定位方法

### 8.1 原厂固件事实（反汇编，VMA 已按 0x03000000 校准）

固件里**只有一个按键检测器** `0x30124c4`，没有独立的"侧键直读"路径。它的流程：

1. `bsr 0x3011cc8`：**读取任何列之前**，先把行准备好——
   `movi r3,136; lsli r3,21` → `0x11000000` 的 `+0x3c`（`IO_DIPLEX2`），
   `ori r2,65024`（`0xFE00`）置位，把 LCD_DB0–DB4 切成 GPIO；
   `movih r3,5137`（`0x1401` 高半字 = GPIOC 块），`andni r2,3968` 清 dr；
   随后 `0x301c0f4(pin,0)` 对 pin **71,72,73,74,75** 逐行拉低。
2. `movi r0,50; bsr 0x2e1bc`：延时，等列电平稳定。
3. `bsr 0x301243c`：`ld.w r0,(r3,0x50)` 读 GPIOB_EXT，`zext r0,r0,20,17`
   取 **bit[20:17] = pin 49–52**（4 条列）；`cmpnei r0,15` 判断是否按键。
4. 逐行扫 `0x3012448(row)`（跳转表支持 8 个行脚 71–78），按键计数索引
   键码表 `0x3084778`，得到功能键码交给 `0x3012530` 起的 UI 处理。
5. 键盘任务 `0x30124c4` 只被 `0x3012544` 调用一次：所有按键都走这条路径。

结论：**DM36 的按键是在"先拉低行、再读列"的矩阵回路里识别的**，不存在
DM32 那种"侧键空闲态直接把列拉到地、单独读列"的路径。

### 8.2 OpenDMR 的差异（根因）

`src/drivers/keys.c`：

- `keys_read_buttons()` 在**行空闲**态直接读 `PIN_KEY_3`/`PIN_KEY_4`（= 51/52）
  判断 `KEYS_BUTTON_SK1/SK2`。这是 DM32 的接法（侧键把列直连到地）。
- `keys_read_keypad()` 才会设置 `IO_DIPLEX2 |= ROWS_AS_GPIO` 并拉低行扫描矩阵。

DM36 的侧键没有"直连列到地"的回路，`keys_read_buttons()` 读到的列一直是高，
于是 `input.c:read_keys()` 的 mask 里永远没有 `UI_KEY_SK1/SK2` 位——没有
PRESS/LONG/RELEASE 事件，`keymap.c` 里 SK1 短按（FM 收音机）/长按（锁定）自然
无从触发。UI 与输入任务本身是好的：`fkey.py sk1` 直接注入事件有反应即证明这点。

历史证据：`297b1d5` 只实测并映射了 6 个矩阵位置（0/4/12/13/14/15），
提交说明明确"其它未测位置保留 DM32 映射，不一次性猜测 18 项"；
`dm36/docs/dm36-porting.md` 第 6 节清单里 "SK1/SK2 实际 GPIO（DM32=51/52）"
至今未勾选。**这两个键从来没有实测过。**

### 8.3 定位步骤（一次实机，区分三种情况）

用新工具 `dm36/tools/debug/dm36_keyscan.py`（电台在线、开机）：

```powershell
py dm36\tools\debug\dm36_keyscan.py sk1   # 提示松开->回车，按住 SK1->回车
py dm36\tools\debug\dm36_keyscan.py sk2
py dm36\tools\debug\dm36_keyscan.py ptt
```

它同时给出固件 `keys_read_buttons()` 的位、调用 `keys_read_keypad()` 的矩阵位、
以及三个 GPIO_EXT 口的原始电平变化，判定：

1. 固件位出现 SK1/SK2 变化但 UI 无动作 ⇒ 故障在 `input.c`/`keymap.c`/UI 绑定；
2. 原始 GPIO 有变化、固件位没有 ⇒ 引脚号不对，把实测 pin 填进
   `board_dm36.h` 的 `BOARD_PIN_KEY_3/4`（独立文件，DM32 不受影响）；
3. 原始 GPIO 也没有变化 ⇒ 侧键需要"拉低行"才形成回路，是矩阵里的位置；
   记录按住时哪一行 / 哪一列被拉低，把该 (row,col) 加进 `BOARD_KEY_INDEX`，
   或把它映射成 `KEYS_BUTTON_SK1/SK2`。

工具编译校验：`py -m py_compile dm36\tools\debug\dm36_keyscan.py` 通过。

### 8.4 修复落地原则

三种情况的修复都只改 `src/board/board_dm36.h`（DM36 专属板级文件）或
`src/board/dm36/` 下的独立文件，共享 `keys.c`/`input.c`/`keymap.c` 保持上游原样，
与本项目"DM36 独立、DM32 零改动、上游冲突最小"的约定一致。

---

## 9. 离线闭环结果（2026-11-26）

本节记录"不需要人工测试即可从原厂 Flash/反汇编确定"的结果，以及明确不能靠静态证据改动的项目。

### 9.1 镜像头与程序 Flash 起点

- 原厂 `dm36-program-20261125-1933.bin` 整个 1 MB 中**不存在** `BFUV32` 魔数；文件开头是向量/引导代码 `74 68 64 0c 00 10 00 03 ...`。
- 应用区从文件 `0xC000`（VMA `0x0300C000`）开始，入口字为 `2c 11 01 c0`；OpenDMR 的 `ckcpu.ld`、`fw_update.py`、`dm32_dump.py` 已经全部使用 `0xC000` / `0x0300C000`，**无需修改**。
- `BFUV32-V2` 是 OpenDMR/OpenDM32 的发行包装头，不是 DM36 原厂头。`tools/debug/fw_update.py` 会自动剥掉 256 字节头；DM36 构建继续生成 `_BFUV32.bin` 是安全的发行约定，**无需改成原厂裸头**。

### 9.2 CPS 机型码

原厂 CPS 处理函数在 `0x3029200` 附近，按访问类型分支。访问类型 `9` 返回 8 字节内存范围描述符：

```text
VMA 0x30b1068: 00 30 6e 00 ff ff ff 00
```

它不是 OpenDMR `cable_link.c` 里的 `CPS_ACCESS_RADIO_INFO` 结构（OpenDMR 的 radio info 是 `struct_version/radio_type/git_revision/build_date_time/flash_id/features`）。因此：

- 原厂固件中没有找到可直接映射为 `BOARD_CPS_RADIO_TYPE` 的数值。
- 继续沿用 `board_dm32.h` 的 `11` 作为占位；`board_dm36.h` 中的覆盖仍保持注释状态。
- 这一项不能靠固件分析闭环，不能猜改。

### 9.3 已从原厂固件确认并落地的板级值

- 按键矩阵：行 `71..75`、列 `49..52`、`IO_DIPLEX2 |= 0xFE00`、5×4；已经显式写入 `src/board/board_dm36.h`。
- LED/PTT：`0x3001600` 附近初始化 pin 32/33（LED）和 pin 43/41，其中 pin 43 与既有 `BOARD_PIN_PTT=43` 一致；当前继承值不需要改。
- 原厂没有发现与 DM32 不同的电池 ADC 系数、旋钮脚、键盘背光脚或软 SPI 脚的可信常量；这些仍保持 DM32 值，不猜改。

### 9.4 LytLink 蓝牙链路闭环

已按原厂 AT 协议把控制面与写频链路补齐：

- `AT+VER?` 响应解析并缓存到 `bluetooth_version()`。
- `AT+MICGAIN=15` / `AT+SPKGAIN=25` 纳入初始化。
- `+DATA:00,<n>` / `+ADATA:01,<n>` 改为"头部 + 长度 + 二进制载荷"状态机，避免载荷中的 `\r` / `\n` 被当作行结束。
- 收到的 CPS 请求通过 `cable_link_inject()` 进入原有 CPS 请求缓冲，由 `cable_link_task()` 统一处理。
- 蓝牙请求打上 2 秒有效标记，`BOARD_CPS_REPLY_OUT` 只把对应回复镜像到 UART2；有线 CPS 回复不再串到蓝牙，DM32 默认钩子为空，构建行为不变。
- CPS 客户端的 `D S <divisor>` 提速协商在蓝牙通道上按“老固件”回 `D S 0`：LytLink 的 UART2 固定 115200，提速命令只会改 UART0。
- `READY` 重新下发初始化命令；关闭蓝牙时用 `CONN` 解析出的远端地址发 `AT+DISC=<addr>`。PTT 由机器自身控制，不接入耳机 `PTTKEY`。

代码位置：`src/board/dm36/bluetooth.c/.h`、`src/services/cable_link.c/.h`、`src/board/board.h`、`src/board/board_dm36.h`。

### 9.5 仍不能靠固件分析闭环的项

以下项缺少原厂反汇编证据或本来就需要实机响应，保持不猜改：

- 完整 `IO_DIPLEX0/1/2`、GPIO DDR/DR、IOMGR_REN 初值。
- FD6818 软 SPI 脚 `SCL/SDA/SCN/GP0/GP1` 的最终确认。
- PA/LNA/MIC/AUDIO_SW/AUDIO_AMP 的最终 GPIO 确认。
- 电池 ADC 系数、旋钮 A/B、键盘背光的 DM36 专属值。
- 蓝牙模块电源/复位脚：原厂 `0x30619ec` 附近出现立即数 `175<<1` 和 `48`，但原厂 GPIO API 编码与 OpenDMR pin 编号不同，不能静态映射到 `board_dm36.h`。
- CPS 机型码：见 9.2。

### 9.6 蓝牙链路深度逆向（2026-11-28）

对 `stock.bin` / `s3.asm` 做了系统性逆向，纠正了此前多处误判。以下地址均为文件偏移（= 反汇编地址，运行 VMA 加 0x03000000）。

#### 9.6.1 原厂 UART2 初始化：`0x1c968`

开机流程 `0x5fff2` 在硬件标志 `0x3fa24` 的 bit3 置位时，以 `r0=115200` 调用 `0x1c968`。完整序列：

```
0x11000034 &= 0xFFFE1FFF        IO_DIPLEX0：清 bit13-15（引脚复用）
REG(0x17000078) = (v & ~0xFF00) | 0x2100    PIC：路由 UART2 中断
LCR |= 0x80; DLL = (clock_apb>>4)/115200; DLH = 高字节; LCR &= ~0x80
IER = 0
LCR = 0x03                      8N1
FCR = 0x67                      FIFO 使能 + 复位 RX/TX
IER = 5                         RX 数据可用 + RX 线路状态中断
irq_register(0x2cdcc, 45)       注册 UART2 的 IRQ45 中断服务程序
```

发送函数 `0x61a2c`：轮询 `USR(0x1409007c) & 2`，写 `THR(0x14090000)` —— 与 OpenDMR `uart2_write()` 完全一致，证实基址 `0x14090000` 正确。

接收函数 `0xe088c`：轮询 `LSR(0x14090014) & 1`，读 `RBR(0x14090000)`，字节存入 `0x3fca0` 缓冲区（长度 `0x4010a`），帧首必须是 `+` 或 `O`。——与 OpenDMR `uart2_read()` 一致。

#### 9.6.2 关键纠正：`0x6f344(handler, irq)` 是中断注册，不是 GPIO/时钟配置

此前把 `0x1c968` 最后的 `0x6f344(0x2cdcc, 45)` 误判为 GPIO 配置表。证据链：

- `0x6f30c`：`vector[irq-32] = handler`，向量表基址 `0x45a70`；
- `0xc4136` 中断分发器：`mfcr cr<0,0>` 取中断号，从 `0x45a70` 取函数指针 `jsr`；
- 其他调用都是成对模式：`0x6f344(0x2cd68, 44)`=UART1、`(0x2c588,60)`、`(0x2c580,59)`、`(0x2c538,61)` 等；
- `0x2cdcc` 是 ISR 代码地址，不是数据。

结论：原厂 UART2 用**中断接收**（IER=5 + IRQ45 ISR），OpenDMR 用轮询（IER=0）。这是一处设计差异，但试过 IER=5 后 loopback 仍不通，故不是硬件不工作的根因。

#### 9.6.3 蓝牙 GPIO 初始化：`0x619ec`（此前判断有误）

开机 `0x60150` 调用。受状态位 `0x40125 & 0x20` 控制：

```
if (0x40125 & 0x20) {
    gpio_api(175<<1 = 350)      // 库函数 0xfd02e324，非 OpenDMR 的 gpio_output
    gpio_api(48)                // 库函数 0xfd02c5e4
}
0xf900(4, 194<<3 = 1552, 0x400cc, 40)    // 互斥保护的 GPIO 配置
0x400db = 0; 0x400f3 = 0
```

此前的 `0x6e324`/`0x6c664` 地址换算有误；这两个调用走的是原厂 GPIO 库（参数 350/48 是库内部编号，不是 OpenDMR 的全局 pin 号），不能直接照搬。

#### 9.6.4 蓝牙任务与 AT 协议全貌

- 硬件存在标志：`0x3fa24 & 8`；所有蓝牙初始化都受此位控制。
- AT 命令字符串表：`0xba948`–`0x0bab88`，共 27 条，包括
  `AT+VER?` / `AT+LENAME?` / `AT+PIN?` / `AT+DNAME?` / `AT+AUTOCONN?` / `AT+AGHF?` /
  `AT+MICGAIN=15` / `AT+SPKGAIN=25` / `AT+MICEN=0/1` / `AT+SPKEN=0/1` / `AT+AUDIO=0/1` /
  `AT+SCAN=1/2` / `AT+LESCAN=1/2` / `AT+CONN=` / `AT+DISC=` / `AT+DATA=00,` / `AT+ADATA=01,`
  响应：`READY` / `CONN` / `DISC` / `SCAN:xx` / `HOSTDEVICE` / `PTTKEY` / `PTTBATT` / `HFREQ` /
  `VER:` / `LENAME:` / `PIN:` / `+DATA:00` / `+ADATA:00` / `ADATA` / `DATA`。
- UI 字符串：`LytLink` / `Bluetooth` / `BT On/Off` / `BT Pairing` / `BT Names` / `BT SPK Gain` /
  `BT Mic Gain` / `BT Pin Code` / `BT PTT Pair` / `LytLink Ver:` / `LytLink Not Open!` /
  `BT connected!` / `BT disconnected!`。整机版本 `DM36.NRFB.01.026`（2022-06-27）。
- 解析主函数 `0x61ba4`：以 RX 缓冲首字节 `+` 为帧起始，逐条 strcmp 匹配响应，置状态位。
- 命令构造 `0x61a88`、发送 `0x62510`、开机首批 `0x625a0`。
- 模块版本缓存：原厂在 `0x61bf8` 从响应解析，OpenDMR 已对应实现 `module_version` / `last_event`。

#### 9.6.5 OpenDMR 实测对照（2026-11-28）

- UART2 寄存器**可读写**：按正确顺序（LCR bit7 → DLL/DLH → LCR=3）后 `DLL=0x2D`(45)、`IER=0x5` 均可读回。此前"DLL 读回 0"是写序错误的误判。
- **内部 loopback 失败**：`MCR bit4=1`（TX 内部回 RX），发 `0x55` 后 `LSR=0x60`、`RXRDY` 恒 0；FCR 用 `0x07/0x67/0xC7/0x00` 均无效；用固件 `uart2_write()` 发也一样。
  → UART2 的移位寄存器/波特率发生器不工作，不是引脚、波特率、IER 或轮询方式的问题。
- 时钟/外设寄存器对照：`0x11000030=2`（与原厂一致）、`0x160000d2=0x5A`（原厂 `|=3`，实测置位到 `0x5B` 后 loopback 仍失败）、`CLK_MGR0x2c=0x00FF07FF`（试过 `0xFFF0FF3C` / `0xFFFFFFFF` 均无效）。
- GPIO 软件扫描：在固件 RAM 中高速采样全部 GPIO_EXT，`bt_gpio_scan()` 未发现任何与 UART 发送相关的翻转脚（GPIOC pin83 为空闲时也翻转的干扰）。

**最终验证**：完整复现原厂 `0x1c968` 全部序列（IO_DIPLEX0 清 bit13-15 + PIC `0x17000078=...0x2100` + 正确 DLL/DLH + FCR=0x67 + IER=5）后，内部 loopback 仍为 `LSR=0x60`。**排除全部软件配置差异**。

**结论**：OpenDMR 的 UART2 软件实现与原厂逐字节一致，基址、波特率、IER、收发函数、引脚复用、PIC 配置都正确；但 UART2 硬件逻辑在此环境下不工作（内部 loopback 失败）。软件层面已无法解释，需实机量 UART2 引脚/模块供电才能继续。

#### 9.6.6 遗留诊断代码

`src/board/dm36/uart2_dm36.c` 中保留了本轮分析用的 `bt_gpio_scan()` / `bt_uart2_dump()` 及全局数组 `bt_scan_toggles[]` / `bt_uart2_regs[]`。确认诊断完成后应删除，避免进入正式固件。
