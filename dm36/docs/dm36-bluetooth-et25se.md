# DM36 蓝牙子系统（ET25SE 模块）

本文汇总 DM36 蓝牙功能的资料分析：模块手册、原厂固件、以及 OpenDMR 中已有的实现。
目标是让后续开发能直接查到引脚、AT 指令、数据格式、原厂行为证据和待办事项。

## 1. 结论速览

- DM36 的蓝牙功能由一颗独立的 **ET25SE 双模蓝牙音频模块**（易联易通 ELET）承担，主控 MCU 通过 **UART2 @ 115200 8N1** 用 AT 指令控制它。
- BLE GATT / SPP / HFP 协议栈全部在模块内部，主控只看到 AT 命令和透传数据。原厂固件里**没有** UUID 字符串，也没有 BLE 协议栈代码，这一点已核实。
- 三条链路可并发，原厂 `AT+CONN?` 一次返回三行，分别对应耳机、无线 PTT 和写频 APP。
- 原厂固件 `DM36.NRFB.01.026` 中找到了完整的 AT 指令字符串池，与手册逐条吻合；本项目 `src/board/dm36/bluetooth.c` 已按这些指令实现了驱动，但 **PTT 按键/电量目前只记录为调试事件，未接入发射和 UI**，见第 10 节。

## 2. 资料来源

| 资料 | 路径 / 标识 | 说明 |
|---|---|---|
| 模块手册 | `C:\Users\Administrator\Desktop\ET25SE_Datasheet_v3.6.pdf` | 19 页，2025-12-18，V3.6。注意：全文无 "DM36"，型号是 ET25SE |
| 原厂固件 | `C:\Users\Administrator\Desktop\C7000_DM36_NRFB_026_20261012.bin` | 886,436 字节，原厂固件（非备份），内部版本串 `DM36.NRFB.01.026` |
| 现有实现 | `src/board/dm36/bluetooth.c` / `.h` | OpenDMR 的 LytLink 服务，UART2 轮询，无中断 |
| 现有驱动 | `src/board/dm36/uart2_dm36.c` / `.h` | 16550 类 UART，原厂基址 `0x14090000` |
| 现有菜单 | `src/board/dm36/bluetooth_menu.h`、`src/app/menus.c` | 蓝牙菜单 |

提取方法（可复现）：PDF 用 PyMuPDF 取文本（`pdftotext` 会丢失中文）；固件用 Python 正则提取 ASCII 串和 GBK 中文串，按偏移定位字符串池。

## 3. 模块规格（手册第 2–4 页）

| 项目 | 参数 |
|---|---|
| 蓝牙规范 | BT 2.1+EDR + BT5.4（BLE），双模 |
| 协议 | HFP（HF/AG）、A2DP、GATT/GAP、SPP |
| 频段 | 2.4–2.48 GHz ISM |
| 发射功率 | Class 2 / 1.5 可定制，最大 6 dBm |
| 接收灵敏度 | LE GFSK 1 Mbps @30.8% PER：−91 dBm；GFSK 1 Mbps @0.1% BER：−90 dBm；π/4-DQPSK 2 Mbps：−88 dBm；8-DPSK 3 Mbps：−86 dBm |
| 供电 / 电流 | 3.3 V（3.0–3.6 V），工作电流 < 35 mA |
| 尺寸 | 15.2 × 14 × 2.5 mm，20 半孔引脚；PIN20 外接 2.4G 天线 |
| 温度 | 工作 −20~+70 ℃，存储 −40~+85 ℃ |
| 内核 | 内置 48 MHz MCU + 音频 CODEC，UART、DAC_OUT、LINE_IN、MIC |
| 其他 | OTA 空中升级、SNIFF 低功耗、主从一体；BLE 与 BT2.0 可同时工作互不干扰 |

手册定位的典型应用就是「对讲机蓝牙音频 + 数据（BLE PTT 控制）」和「对讲双模手咪」，与 DM36 用途一致。

## 4. 三链路架构

`AT+CONN?` 的三行返回值正好是 DM36 的三项业务：

```
+CONN:ABBF08132100,AG            BT2.0 耳机（模块作 AG 音频网关）
+CONN:07AB00101B00,PTTKEYDEVICE  BLE 无线 PTT 指环（模块作 BLE 主）
+CONN:22033FCC3165,HOSTDEVICE    写频手机 APP（模块作 BLE 从）
```

主控解析时应按后缀 `AG` / `PTTKEYDEVICE` / `HOSTDEVICE` 区分设备类型，不要只按行号。

## 5. 写频 APP（LytLink / BLE 透传）

原厂 UI 中这项功能叫 **LytLink**（中文「智联」），菜单项有 `LytLink`、`LytLink Not Open!`、`LytLink Ver:`，版本信息区有 `LytLink Ver:`。

- 角色：模块作 BLE 从设备，手机 APP 作主设备连接；事件前缀 `HOSTDEVICE`。
- UUID（手册第 16 页）：主服务 `0xFFE1`，`0xFFE2` = Notify（模块→APP），`0xFFE3` = Write（APP→模块）。

| 方向 | APP 侧 | 模块串口侧 |
|---|---|---|
| APP 写频下发 | 写 `0xFFE3` | `+DATA:00,<len>\r\n<data...>` → 主控解析 |
| 模块回传 / 读频 | Notify `0xFFE2` 接收 | 主控发 `AT+DATA=00,<len>\r\n<data...>` |

- Notify 单次 **≤512 字节**；主从模块间 `AT+ADATA=00/01` 单次 **≤200 字节**。
- 广播名 `AT+LENAME=`（≤16 字节），默认名 `BFDM36`；配对码 `AT+PIN=`（默认 `0000`，最多 16 位）。
- 数据为 ASCII + `\r\n`，手册示例是可打印字符。若写频协议含二进制，须先验证模块对 `0x00/0x0D/0x0A` 是否原样透传，超过长度上限要自行分片重组。

**本项目现状**：`bluetooth.c` 已实现 `write_cps_frame()`（同时在 `DATA` 和 `ADATA` 两个通道上收发）、CPS 帧注入 `cable_link_inject()`，并兼容 Web Serial CPS 的 `D S<divisor>` 命令。设置以类型 `0x42544C54`（`"BTLT"`）存入 custom_data。

## 6. 耳机音频（HFP）

模块作 **AG 音频网关（主）**，主动连接蓝牙耳机：`AT+AGHF=0`（默认值）。`AT+AGHF=1` 为 HF 从模式，V3.6 新增的从模式电话控制指令仅在该模式有效，对讲机场景一般不用。

连接流程：

1. `AT+SCAN=1` 搜索，逐条返回 `+SCAN:<MAC>,<COD>,<RSSI>,<NAME>`，以 `+SCAN:000000000000` 结束；
2. `AT+CONN=<mac>` 连接，成功返回 `+CONN:<mac>,AG`；或 `AT+SCAN=2` 自动连信号最强耳机；
3. `AT+AUDIO=1` 打开 SCO 语音通道（仅主模式有效），状态事件 `+AUDIO:1` / `+AUDIO:0`；
4. `AT+AUTOCONN` 自动回连上次音频设备和 BLE PTT（连上耳机后默认打开）；
5. `AT+DISC=000000000000` 断连并清除 link key，不再重连。

音频路由（硬件设计要点）：

| 方向 | 链路 | 模块引脚 | 指令 |
|---|---|---|---|
| 下行：对讲机收 → 耳机 | 对讲机音频 → `LINE_IN` → BT → 耳机喇叭 | PIN14 | `AT+SPKEN=1`；`AT+SPKGAIN` 15~30；`AT+HFMICGAIN` 0~14（默认 3） |
| 上行：耳机麦 → 对讲机发 | 耳机麦 → BT → `DAC_OUT` → 对讲机 MIC 输入 | PIN11 | `AT+MICEN=1`；`AT+MICGAIN` 15~30 |

- 其他引脚：PIN1 `UART_RXD`、PIN2 `UART_TXD`、PIN8 `SR/GPIO8`（拉低 1 秒再拉高复位）、PIN9 `VCC` 3.3 V（建议串 P-MOS 做电源开关）、PIN10/PIN19 数字地、PIN12 模拟地、PIN13 MIC、PIN15 MICBIAS、PIN20 RFANT。未用 GPIO 直接 NC。
- PCB 上 PIN10/PIN19 数字地与 PIN12 模拟地必须分开，否则底噪明显。
- 增益参数掉电保存且三种模式同步；耳机端显示名用 `AT+DNAME=`（≤20 字节）。
- 原厂菜单对应：`BT SPK Gain` / `BT Mic Gain`、`BT + int spk`、`BT or int mic`（中文「智联下本机」「智联或本机」）。

## 7. 无线 PTT（BLE 主 → 指环/手咪）

- `AT+LESCAN=2`：自动连信号最强的 PTT，要求指环贴近对讲机，**RSSI > −60 dBm**；成功返回 `+CONN:<mac>,PTTKEYDEVICE`。
- `AT+LESCAN=<mac>`：按已知 MAC 指定连接（适合量产绑定）。原厂固件里还出现了 **`AT+LESCAN=1`**，手册 v3.6 未记载这条，推测是扫描/列举附近设备，需实机验证。
- `AT+LEDISC=000000000000`：断开并清除 BLE Link Key。
- 按键事件：`+PTTKEY:1` 按下 / `+PTTKEY:0` 松开。
- 电量：已连接 PTT 每 **5 分钟**主动上报 `+PTTBATT:<0~100>`（对应 3.3–4.15 V），`AT+PTTBATT?` 查最近值。原厂固件中有电量档位字符串 `3900mV` `3800mV` `3700mV` `3500mV` `3300mV`。
- `AT+ADATA=00/01,<len>\r\n<data>` 可做主控 ↔ PTT 双向数据通信，单次 ≤200 字节。
- 原厂菜单对应：`BT PTT Pair`（中文「智联 PTT」）、`PTT Pair`、`PTT Name`、`PTT BatVolt`、`PTTBATT`、`Connect PTT` / `Disconnect PTT`、`PTT No Linked!`、`Volt Empty!`，以及 `Bluetooth Vox`（中文「蓝牙声控」）。

**本项目现状**：`bluetooth.c` 的 `handle_line()` 目前对 `PTTKEY` / `PTTBATT` / `HFREQ` 只调用 `store_event()` 存为开发信息（见 `bluetooth.c:310-315`），**尚未用于发射控制、电量显示或 VOX**。这是最主要的后续工作。

## 8. AT 指令参考（原厂固件实际使用）

原厂固件的 AT 指令字符串池位于文件偏移 `0xAEA48–0xAECF8`，4 字节对齐。本项目源码注释中记录的运行时地址为 `0x030ba948–0x030bab90`。

| 类别 | 指令 |
|---|---|
| 查询 / 配置 | `AT+VER?` `AT+AGHF?` `AT+AGHF=0/1` `AT+LENAME?` `AT+LENAME=` `AT+PIN?` `AT+PIN=` `AT+DNAME?` `AT+DNAME=` `AT+AUTOCONN?` |
| 音频 | `AT+AUDIO=0/1` `AT+MICEN=0/1` `AT+SPKEN=0/1` `AT+MICGAIN=15` `AT+SPKGAIN=25` |
| BT2.0 耳机 | `AT+SCAN=1/2` `AT+CONN=<addr>` `AT+DISC=000000000000` |
| BLE / PTT | `AT+LESCAN=1/2` `AT+LESCAN=<macaddr>` `AT+LEDISC=000000000000` |
| 数据透传 | `AT+DATA=00,<len>\r\n<data>` `AT+ADATA=01,<len>\r\n<data>` |
| 主动上报 | `READY` `CONN` `DISC` `SCAN:<mac>` `SCAN:000000000000` `HOSTDEVICE` `PTTKEY` `PTTBATT` `HFREQ` `VER:` `LENAME:` `PIN:` `+DATA:00` `+ADATA:00/01` |

格式：`AT+<CMD>[op][para...]<CR><LF>`，响应 `+<RSP>:...<CR><LF>`，`<CR>`=0x0D、`<LF>`=0x0A。上电后必须收到 `+READY` 再发指令。

与手册的差异（需实机核验）：

- 固件使用 `AT+LESCAN=1`，手册只记载 `=2` 和 `<macaddr>`。
- 固件未出现 `AT+SCAN=0`（手册里的停止扫描）。
- 固件有 `HFREQ` 关键字，手册未列出。

## 9. 原厂固件证据

| 项目 | 结果 |
|---|---|
| 大小 | 886,436 字节（0xD86A4） |
| 封装头 | `0x00`: `BFUV36-V1`，`0xFF` 填充至 `0xFC`，`0xFD–0xFF`: `END`，共 256 字节 |
| 载荷 | `0x100` 起共 886,180 字节，ARM Thumb-2 机器码；无 ELF / 压缩签名，尾部大量 `0x00` |
| 熵 | 7.04，未加密代码段 |
| 版本串 | `0xA50BC`: `DM36.NRFB.01.026` |
| 编译日期串 | `0xA50D0`: `2022-06-27`（文件名 `20261012` 是发布/导出日期） |
| 子版本 | `D1.01.01.004`、`S1.00.01.001`、`C1.00.01.001`、`R1.00.01.001`、`LM.00.00.001` |
| RTOS | 多任务：`task cds`、`task sound`、`task usb`、`task CallDisp`、`task CodeSw`、`task ScanDisp`、`task TmrHnd`、`task InputAlter`、`Led Manage` |
| USB 写频命令 | `0xA6F00` 附近：`PROGRAM`、`PON-PIC`、`PSEARCH`、`DP570UV`、`PASSSTA`、`PASWORD`、`PCTESTM`、`RTCITEM`、`DEL-RCD`、`IDCHECK`、`SYSINFO`、`588999` |
| 语言 | UI 中英双语，中文为 GBK 编码 |

关键判断：固件中没有 `0xFFE1/FFE2/FFE3` 等 UUID 字符串，也没有 BLE 协议栈代码 → BLE 协议栈在 ET25SE 模块内部，主控只做 AT 控制，写频数据经 `AT+DATA=00` / `+DATA:00` 透传。

## 10. 当前实现（2026-11-30 重构后）

代码已按本文分析重新开发并通过编译（`make BOARD=dm36`，无警告；DM-32 配置下语法检查也通过）。

| 文件 | 状态 |
|---|---|
| `src/board/dm36/bluetooth.h` | 完整 API：身份、增益、音频通道、耳机扫描连接、PTT、CPS 透传 |
| `src/board/dm36/bluetooth.c` | 修正 `AT+AGHF` 语义（固定 AG=0，不再当音频开关）；配置加 `BTC1` magic 使旧布局失效；新增配对码、两个增益、两个音频通道开关、PTT 无锁设置；`CONN`/`DISC` 按 `AG`/`PTTKEYDEVICE`/`HOSTDEVICE` 后缀分别维护三条链路；`+PTTKEY` 经 `ui_post()` 注入 `UI_KEY_PTT`（走 tx_screen 的 TOT/提示音）；`+PTTBATT` 缓存并在菜单显示 |
| `src/board/dm36/bluetooth_menu.h` | 标准 `ui_list_t` 菜单，文本 id 仍在 `TEXT_COUNT` 之外，不影响 DM-32 |
| `src/app/menus.c` | 入口从 `UI_ITEM_SCREEN` 改为 `UI_ITEM_LIST`，指向 `bluetooth_menu` |
| `src/Makefile` | DM-36 打包头改为 `BFUV36-V1`（原厂一致），DM-32 仍为 `BFUV32-V2` |

**新菜单结构**（参照原厂「蓝牙 / 智联」菜单）：

```
蓝牙互联
├─ 蓝牙开关              On/Off
├─ 搜索耳机              触发 AT+SCAN=1
├─ 蓝牙广播名            AT+LENAME，字母数字 ≤15
├─ 配对码                AT+PIN，4~16 位数字
├─ 耳机设备              扫描结果列表，选中即 AT+CONN
├─ 断开耳机              AT+DISC
├─ 音频设置
│   ├─ 耳机音量          AT+SPKGAIN 15~30
│   ├─ 麦克风增益        AT+MICGAIN 15~30
│   ├─ 蓝牙+本机喇叭      AT+SPKEN
│   └─ 蓝牙或本机麦       AT+MICEN
├─ 无线 PTT
│   ├─ PTT 配对          AT+LESCAN=2
│   ├─ 断开 PTT          AT+LEDISC
│   ├─ PTT 电量          +PTTBATT 百分比
│   └─ PTT 无锁          PTTKEY 是否带 UI_KEY_FROM_VOX
└─ 蓝牙信息              版本、广播名、地址、耳机/PTT 链路、电量、最后事件
```

配置以 `0x42544C54`（`"BTLT"`）存入 custom_data，新 magic `BTC1` 会让旧布局自动回退到默认值。DM-32 无蓝牙硬件，`bluetooth.c` 在非 `BOARD_DM36` 下编译为空；UART2 逻辑不要挪进共享的 `drivers/uart.c`。

编译命令：

```bash
cd src
make BOARD=dm36 CROSS=csky-elf-noneabiv2-
```

工具链位于 `toolchain/MinGW/csky-elf-noneabiv2-tools/bin`，需加入 `PATH`；生成 `build/opendmr_dm36_BFUV32.bin`（文件名沿用旧习惯，但内容已是 `BFUV36-V1` 头）。

**隔离边界（已验证）**：

- 源文件：`board/dm36/bluetooth.c` 只在 `BOARD=dm36` 时进入 `C_SRCS`（Makefile）。
- 编译：`bluetooth.c` 整体包在 `#if defined(BOARD_DM36)` 内；DM32 下编译为空。
- 引用点：`app/menus.c` 的 `#include` 和 `BT_TEXT_MENU` 入口、`ui/text/text.c` 的 include 和 `text()` 分流，全部有条件编译。
- 板级钩子：`board_dm36.h` 定义 `BOARD_CPS_REPLY_OUT → bluetooth_cps_reply()`；`board.h` 在 DM32 下给出空实现，共享代码无需感知。
- 实证：`make BOARD=dm32 BUILD=build_dm32` 完整编译链接通过；DM32 的 map 文件无 `bluetooth` 符号，ELF 中无 `BFDM36`、蓝牙菜单中文、`AT+AGHF`、`AT+LESCAN`、`PTTKEY`、`BTLT` 等字面量；DM36 产物中这些均存在。DM32 text 段 798,836 字节，DM36 806,868 字节。

## 11. 未解决问题清单

全部只影响 DM-36；DM-32 无蓝牙硬件，不受这些问题影响。

### A. 代码层缺口 —— 状态

A 类 1–11 已全部实现并通过编译（2026-11-30），第 12 项受硬件限制，保留为待验证：

1. ~~停止扫描~~ 已实现 `bluetooth_scan_stop()` → `AT+SCAN=0`；菜单「搜索耳机」按左键切换开始/停止，连接设备、关闭蓝牙时也发停止。
2. ~~自动连最近耳机~~ 已实现 `AT+SCAN=2`，菜单「自动连接耳机」触发。
3. ~~PTT 指定 MAC 绑定~~ 已实现 12 位十六进制输入屏幕 → `AT+LESCAN=<macaddr>`；连接上 PTT 后自动保存其 MAC。
4. ~~BT2.0 音频名~~ 已实现 `AT+DNAME=`/`AT+DNAME?`，菜单「蓝牙音频名」可编辑，`READY` 时同步配置。
5. ~~模拟增益~~ 已实现 `AT+HFMICGAIN=`，菜单「模拟增益」范围 0~14。
6. ~~PTT 电量主动查询~~ 已实现 `AT+PTTBATT?`，PTT 菜单「刷新电量」触发。
7. ~~重启/恢复出厂~~ 已实现 `AT+Z=1`/`AT+Z=2`，「模块维护」子菜单。
8. ~~HF 从模式~~ 已实现 `AT+AGHF=0/1` 角色切换，以及 9 个 HF 电话控制指令（接听、挂断、末号重拨、语音助手、播放/暂停/停止、上一曲/下一曲）；**BLE-APP 语音模式 `AGHF=2` 未实现**（手册标注 TBD、通用固件不支持）。
9. ~~从模式配对可见~~ 已实现 `AT+HFDISCOVER=0/1`，音频设置子菜单。
10. ~~ADATA 从→主~~ 已实现三通道 reply：按请求来源走 `DATA:00` / `ADATA:00` / `ADATA:01`，并新增 `bluetooth_adata_send()` 主动发送。
11. ~~扫描结果只有 MAC~~ 已解析 `+SCAN:<MAC>,<COD>,<RSSI>,<NAME>`，设备列表显示名称、右侧显示 RSSI；全零 MAC 作为扫描结束标志（同时清 `scanning`）。
12. **主控侧音频路由（未实现，受硬件限制）**：DM36 上 `PIN_AUDIO_SW` / `PIN_AUDIO_AMP` / `PIN_MIC_MUT` 由 radio 服务按 FM/DMR 模式控制，`audio_switch()` 是 static，没有蓝牙专用 hook；ET25SE 的 LINE_IN/DAC_OUT 与对讲机音频节点的连接是 PCB 硬连线。代码里贸然操作这些 GPIO 会破坏正常的 FM/DMR 音频路径，因此「蓝牙+本机喇叭」「蓝牙或本机麦」保持只控制模块侧 `SPKEN`/`MICEN`，需要实机确认硬件是否天然满足需求后再决定是否加 hook。

### B. 需要实机验证的协议细节

13. `AT+LESCAN=1` 的确切语义（原厂固件用了，手册没记载）。
14. `0xFFE3` 写入的二进制数据在串口上的编码方式，尤其 `0x00/0x0D/0x0A` 是否原样透传。
15. 超过 512 字节的写频包如何分片与重组；`AT+DATA` 与 `AT+ADATA` 两通道在原厂 CPS 中各承载什么。
16. `+CONN` / `+DISC` 的实际格式（代码同时兼容带 `+`、带 `:` 和旧式 `CONNxx`），以及三条链路后缀是否确如手册。
17. `HFREQ` 事件的含义（只存为调试字符串）。

### C. 功能行为与硬件

18. **写频包无分片保护**：`write_cps_frame()` 按给定长度一次发出，超过 512 字节时模块行为未知。
19. **PTT 并发**：`+PTTKEY` 注入发射已实现，但与本机 PTT 同时按下时的优先级、TOT、提示音、PTT 锁尚未实测。
20. **PTT 电量档位**：目前直接显示百分比；是否要映射到原厂的 3300–3900 mV 档位待定。
21. **蓝牙声控**：ET25SE 手册没有 VOX 指令，当前只实现了"PTT 无锁"（带 `UI_KEY_FROM_VOX`），不是真正的音频声控。
22. **电平与增益标定**：`LINE_IN` / `DAC_OUT` 与 DM36 音频电路的电平匹配未实测。
23. **并发时延**：三链路并存时 BLE 大数据透传对 SCO 语音时延的影响；写频是否应避开通话状态。
24. **上电时序**：`bluetooth_start()` 在 `radio_init()`（调度器启动前）调用，模块晚于电台启动时靠 `+READY` 重发配置，时序未实测。

### D. 交付与后续

25. **没有实机测试**：全部只经过编译验证，未在 DM36 硬件上跑过。
26. **文件名**：DM36 产物仍叫 `*_BFUV32.bin`，内容是 `BFUV36-V1` 头，容易误导刷机的人。
27. **配置迁移**：magic 从 `BTC1` 升到 `BTC2`（配置结构增加了音频名、模拟增益、角色、配对可见、PTT MAC），旧设置会失效，升级后需重新设置一次。
28. **原厂状态机未还原**：如需精确复刻，可安装 capstone 后对字符串池引用处反汇编（当前环境未装）。

## 12. 代码层修复后的验证记录

- `make BOARD=dm36 CROSS=csky-elf-noneabiv2-`：通过，**无警告**；text/data/bss = 810,592 / 4,220 / 346,560 字节。
- DM32 配置下 `bluetooth.c` 语法检查通过（整体仍在 `#if defined(BOARD_DM36)` 内）。
- 新菜单共 13 个主菜单项，3 个子列表（音频设置 7 项、无线 PTT 6 项、电话控制 9 项、模块维护 2 项）。
- 新 API 见 `src/board/dm36/bluetooth.h`：`bluetooth_scan_stop()` / `bluetooth_auto_connect()` / `bluetooth_set_audio_name()` / `bluetooth_set_hf_mic_gain()` / `bluetooth_set_audio_role()` / `bluetooth_set_discoverable()` / `bluetooth_ptt_battery_query()` / `bluetooth_set_ptt_mac()` / `bluetooth_hf_command()` / `bluetooth_adata_send()` / `bluetooth_module_command()`。
- 下一步：按文档第 11 节 B/C/D 类做实机测试，重点先验证 AT 指令格式、PTT 注入发射和写频透传。
