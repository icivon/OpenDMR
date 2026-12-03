<!-- Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM -->
<!-- DM36 adaptation by BG2LNY -->

# DM36 剩余工作清单

> 本文只保留未确认、未解决的问题，以及实机验证步骤和复核命令。已确定、已修复的历史过程不再记录。
>
> 目标设备：DM36（HR_C7000 / CK803S，FD6818B，240×320 ST7789，无 GPS，无独立 P1/P2）。原厂寄存器、校准数据与蓝牙协议分析仍在 `dm36/docs/dm36-stock-firmware-analysis.md`、`dm36/docs/dm36-stock-fd6818-writes.md`。

## 1. 待实机验证

### 1.1 合成器与射频

当前 DM36 产物：`src/build/opendmr_dm36_BFUV32.bin`。刷入后按以下顺序确认：

1. 机型页看合成器状态；不应显示 `no lock`。
2. 读芯片 ID：`fdr 0x00` 期望 `0x4829`。若异常，先用 `fda` 导出寄存器，对照原厂表。
3. FM 12.5 kHz 收听：确认啸叫/杂音是否消失。
4. FM 发射：另一台电台确认能否听到话音；声音过小再调 `src/board/dm36/trx_dm36.c` 的 `set_mic_gain()` 台阶。
5. 数字模式（DMR / P25 / NXDN / M17）接收：有信号时确认是否显示 ID、是否有声音。
6. 数字模式发射：确认对端是否能解出话音。

回退/调参点：

| 项 | 位置 | 调整方向 |
|---|---|---|
| DMR DAC 增益 | `trx_dm36.c` 的 `0x48 = 0xB2FD` | 若数字接收失真，先回退 `0xB2F5` |
| DMR `0x2B` | `trx_dm36.c` | 原厂 `0x00E0`，上游 FD6818B `0x0700`；数字接收异常时二分 |
| 带宽字 | `trx_dm36.c` 的 `set_bandwidth()` | FM 25k `0x3028`、12.5k `0x3048`、6.25k `0x205C`、DMR `0x0048` |
| AM 带宽 | `trx_dm36.c` | 当前走 12.5k；原厂另有 `0x2028` / `0x205C`，待实听后决定 |
| 发射校准字节 | `trx_dm36.c` 的 `0x40` | 当前沿用上游 `0x34EA`；需读 DM36 校准扇区对应字节后再改 |
| 数字发射话音 | 编解码器增益 | 若 P25/NXDN/M17 发射过弱，测 `GCR_MIC1` / `GCR_ADCL` |

### 1.2 按键

待实机确认 `*`（减小/上一个）和 `#`（增大/下一个）在以下位置是否生效且方向正确：

- 通用设置列表
- 联系人详情：呼叫类型、时隙覆盖
- 信道 / VFO 详情
- 快捷菜单
- 电台信息：电池图 bars / dots

若 `*`/`#` 无效，先用 `fkey.py star` / `fkey.py hash` 注入 UI 事件：

- 注入有效、物理键无效：查矩阵位置和 `src/board/board_dm36.h` 的 `dm36_key_index()`。
- 注入也无效：查对应页面的改值事件分支。

数字键仍需在实机上逐个确认；当前 `#` 与数字键可能都从矩阵位置 8 上报。

有意不把 `*`/`#` 加成改值键的位置：卫星 PASS 页（`*` 切换 PASS / PASSES）、FM 收音机（`*` / `#` 搜台）、文本/号码输入、扫描、键位设置、主菜单 `*`/`#` 锁定。

### 1.3 FM 广播收音机（RDA5807A 可用）

用户已确认 RDA5807A 供电正常，原厂固件和当前 OpenDMR 固件均可接收 FM 广播。较早的 I2C 探测曾未读到芯片 ID，但不能代表当前收音机功能不可用。广播音量百分比量化到芯片最低音量档时按静音处理（通常 0–3%）；4% 是首个有声档。此广播接收由 RDA5807A 实现，与 FD6818B 的短波实验分开。

拆机确认 DM36 板上有 **RDA5807A**。RadioFoundry 的 DM36 板级代码给出了可验证的候选连接：PTA25/26（GPIO `0x19`/`0x1A`）为软件 I2C，PTA29（`0x1D`）为低有效使能；其 GPIO 初始化还将 `IO_DIPLEX1` 设为 `0xFFEFFE07`，与本项目此前继承的 DM-32 值不同。

- **实测更正（2026-12-01）**：用户确认 RDA5807A 供电正常，刷入 DM-36 原厂固件时收音机正常。硬件接收链在原厂配置下可用；OpenDMR 无芯片应答不能据此判定硬件故障，应优先对照原厂的使能、GPIO 复用和 I2C 初始化。
- 本项目此前的 `b0f37f2` 探测在未打开 PTA29、且使用 DM-32 pinmux 时执行；通用 GPIO 扫描也会跳过已配置为输出的 `0x19`/`0x1A`。因此旧的无应答结果**不能排除**这组 FM 引脚，之前“总线仍未知”的结论需要重新实测。
- `0xFFEFFE07` 曾作为 DM-36 的 pinmux 候选加入，但实机仍读不到芯片 ID；同时，切换 GPIOB bit 15/21 对音频嗡声没有影响。该覆盖已撤销，暂时沿用此前正常控制音频路径的 pinmux，避免未验证的 FM 配置干扰音频 GPIO。FM 的 PTA25/26 复用仍待确认。
- 驱动仍使用 `src/drivers/rda5807.c` 的 RDA5807 接口。音量旋钮及芯片无应答时的错误处理保持不变。
- **实机结果（2026-12-01）**：通过 `/dev/ttyUSB0` 用数据线升级刷入 `src/build/opendmr_dm36.bin`，207 个扇区写入并读回校验通过，电台重启后串口可响应。刷入后 `dm36_fm_probe 0 0x22` 未发现 `0x58xx` 芯片 ID；`dm36_fm_i2c_scan` 扫描 104 个地址也未发现应答设备。FM 仍未确认可用，当前引脚/使能映射假设尚未得到实机支持；需要继续核对 PCB 版本、引脚复用、电平及芯片供电。

#### 1.3.1 FD6818B 短波接收实验（未校准）

DM-36 VFO 只开放 18–30 MHz 短波实验频段，强制只接收。短波频率会自动限制为 USB/LSB；从其他模式调入短波时切到 USB，模式键只在 USB 与 LSB 间切换。基于 FD6818B 的 87–108 MHz 广播实验频段已移除；独立的 RDA5807A 广播接收功能保留。短波段没有 DM-36 射频前端或校准数据保证，需实机验证合成器锁定、信号强度和可懂度；不能据此宣称支持。

VFO 上可直接输入 8 位频率，例如 `01800000` 调到 18 MHz、`03000000` 调到 30 MHz；DM-36 允许首位输入 0。用默认 `SK1 + *` 切换模式至 USB 或 LSB。改用旋钮调谐时，HF 频段使用 100 Hz 步进。

实机命令（刷入当前 `src/build/opendmr_dm36_BFUV32.bin` 后）：

```bash
py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf call dm36_fm_selftest
py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf mr fm_selftest 3 --width 4

py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf call dm36_fm_probe 0 0x22
py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf mr fm_probe_count 1 --width 4
py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf mr fm_probe_hits 16 --width 4
py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf mr fm_probe_ids 16 --width 4

py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf call dm36_fm_i2c_scan
py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf mr fm_i2c_found 12 --width 4
py tools/debug/dm32dbg.py --elf src/build/opendmr_dm36.elf mr fm_i2c_count 1 --width 4
```

### 1.4 音量旋钮（已实现，待实机确认开机行为）

已实现：独立音量电位器在 ADC channel 0，量程 `0-690` 映射 0-15 档；开机首次读数生效（连续两次一致才采用，避免上电不稳）；档位通过 `trx_set_volume()` + PCM 缩放生效。首页旋钮仍换信道，音量由电位器控制。

待实机确认：把旋钮拧到中间位置开机，音量应直接是该位置（约 7-8/15），而非回到 0。

### 1.5 蓝牙 / LytLink

DM36 主菜单末尾新增“蓝牙”，DM32 不出现。菜单按原厂固件的已确认项目精简：

1. 蓝牙开关：保存软件开关；关闭时停止搜索、断开耳机和 PTT，并关闭自动连接/音频及丢弃后续 CPS 请求。
2. 蓝牙配对：搜索耳机 `AT+SCAN=1`、显示扫描到的可用设备，选中后连接；另有断开操作。
3. 蓝牙广播名：默认 `BFDM36`，最多 15 位字母/数字；`#` 删除，绿键保存。
4. 智联 SPK/Mic 增益：分别调整 `AT+SPKGAIN` / `AT+MICGAIN`，范围 15–30。
5. 智联下本机 SPK / 智联或本机 MIC：切换模块侧 `SPKEN` / `MICEN`。
6. 配对码：4–16 位数字，保存后发送 `AT+PIN`。
7. 智联 PTT：配对/连接、断开、电量查询及“蓝牙声控”选项。

原厂未证实的音频角色、电话控制、模块维护、调试信息等菜单入口已删除；驱动底层保留的部分 AT API 不再提供 UI 入口。PTT MAC 在成功连接后自动记忆，不再要求手动编辑。设置保存在 DM36 专属 `custom_data` 块 `"BTLT"`，不进 `settings_t`，不影响 DM32 的 108 字节布局。

**逐项检查结果**：菜单项均有对应配置或 AT 命令回调；扫描列表解析 `MAC,COD,RSSI,NAME` 并兼容简化格式；PTT 按键事件接入 `UI_KEY_PTT`，电量响应会刷新界面。“蓝牙声控”仅控制 PTT 事件的 VOX 来源标记/防锁定行为，不是音频电平触发 VOX。以上是代码路径检查，不代表模块实测。

**实机限制**：已有 UART2 内部 loopback 记录仍失败，未收到 ET25SE 模块响应。因而开关/配对/音频/PTT 等所有依赖模块回包的项目都还不能判定硬件可用；2026-12-01 已刷入当前 DM36 固件，但本次未复测蓝牙模块。

#### BLE 写频 CPS 串口

蓝牙开关打开后，模块以 `BFDM36`（或已保存名称）提供 BLE 写频连接。连接建立后，蓝牙串口的二进制载荷直接进入 OpenDMR 的 CPS 通道；此功能与菜单中已移除的 HFP 音频角色切换无关：

```text
电脑/手机 --串口原始字节--> LytLink 模块 --+DATA:00,<n> 或 +ADATA:00/01,<n>--> 固件
固件 --AT+DATA=00,<n> 或 AT+ADATA=01,<n>--> LytLink 模块 --串口原始字节--> 电脑/手机
```

固件按请求所在通道原路回复。帧头之后是 `n` 字节二进制载荷，载荷中的 `\r` / `\n` 不参与帧解析；单帧上限 `1536` 字节（`CABLE_LINK_BUFFER_SIZE`）。网页端需要一次发送完整 CPS 请求，等待同一通道的回复后再发下一条。

CPS 命令沿用有线编程线协议，无需新增业务命令：

| 命令 | 用途 |
|---|---|
| `R` | 读取 Flash / EEPROM / 机型信息 / 语言区，频率、信道、设置项都通过这些地址读取 |
| `X` | 4 KB 扇区写入，Prepared → Data → Sector；写频、改设置走这条链 |
| `C` | 写完成后保存设置、设置日期时间、关闭 CPS 界面 |
| `D` | CRC、调试、固件升级等扩展命令；普通 CPS 读写不使用 |

HTML/JS 端只需发送与接收原始字节；帧封装由 LytLink 模块和固件完成，不要把 AT 文本帧暴露给 CPS 业务层。

已分析实际 CPS 源码 `C:\Users\Administrator\Desktop\opendmr-cps-develop`（v0.13.0，入口 `js/radio/link.js`）：

- 当前只有 `navigator.serial`（Web Serial），没有任何 `navigator.bluetooth` / Web Bluetooth SPP 实现；蓝牙入口需要另行适配传输层，但 CPS 的请求/响应语义可直接复用。
- `send()` 先清空接收缓冲，再写完整请求；`receive(n)` 按命令规定的长度取字节，超时 2000 ms，读/写按 1024 字节分块，错误重试 3 次。
- `D S <divisor>` 提速协商会要求电台改 UART0 波特率并 `reopen()` 串口。LytLink 的 UART2 固定 115200，因此固件在蓝牙通道上把 `D S` 当作“老固件”回 `D S 0`，客户端会退回 115200，不会切换速率。
- `C` 命令只等 1 字节且忽略超时，`R` / `X` / `D K` 都有明确响应头，现有 `cable_link` 引擎已能提供。

原厂文档 `dm36-stock-firmware-analysis.md` 的 AT 表确认了 `AT+DATA=00,<n>` / `AT+ADATA=01,<n>` 发送命令；响应侧只列出 `+DATA:00` / `+ADATA:00` / `ADATA` / `DATA`，**没有直接给出 `,<n>` 长度字段**。当前解析中的 `,<n>` 来自本移植的实现约定，仍需 UART2 抓包证实。文档也没有固定芯片型号或版本串，`AT+VER?` 的 `VER:` 只能在实机上读取。

健壮性处理（全部在 DM36 独立文件内，DM32 不受影响）：

- UART2 发送由静态互斥保护；1536 字节 CPS 回复不再在临界区内阻塞系统 tick，音频命令组合同一把锁，避免与 CPS 帧交错。
- 超长帧、蓝牙关闭状态下的帧整帧丢弃，不再截断成“看起来合法”的 CPS 请求。
- `SCAN:` / `HOSTDEVICE` 地址解析限定在字符串长度内；扫描多个地址时正确推进指针，避免重复解析同一地址。
- 回复通道变量改为 `volatile`，避免蓝牙任务和 CPS 任务之间读到陈旧值。
- 蓝牙请求会被打上 2 秒有效标记，`BOARD_CPS_REPLY_OUT` 只把对应的回复送回 LytLink；有线 CPS 的回复不再串到蓝牙。
- 模块的 `READY` 上报会重新下发版本/增益/名称/自动连接命令，避免模块比电台晚启动时配置丢失。
- 关闭蓝牙时停止耳机扫描、用已知地址发送 `AT+DISC=<addr>`，并在 PTT 已连接时发送 `AT+LEDISC`；`+PTTKEY` 事件会通过 `ui_post()` 注入 `UI_KEY_PTT`，但尚未实机验证。

待确认：

- 串口抓 UART2（115200）中 `AT+VER?` 的 `VER:` 响应，记录模块版本。
- 被动模式默认名 `BFDM36` 是否能被电脑/手机搜索到；名称修改是否即时生效。
- 蓝牙耳机话筒/喇叭只做音频；模块模拟音频到音频开关/功放的硬件路由仍需实机确认。
- 网页端实测 `+DATA` / `+ADATA` 两条通道的收发与长包边界。
- 抓 UART2 确认 `+DATA:00,<n>` / `+ADATA:00/01,<n>` 的长度字段格式；当前按该格式解析，尚未由实机响应证实。
- 有线和蓝牙 CPS 同时使用时的请求来源已隔离，但仍建议实机确认两边不会互相干扰。

### 1.6 其他未测项

- CPS 机型码：当前沿用 11，需观察 CPS 行为后决定。
- 电池 ADC 系数：当前沿用 DM32 值，需实测校准。
- 键盘背光、旋钮、个别矩阵数字键的最终引脚/行为，以实机为准。

## 2. 复核命令

### 2.1 构建

本仓库当前 Linux 工具链：

```bash
make -C src BOARD=dm36
make -C src BOARD=dm32 BUILD=build_dm32
```

若要指定其他工具链，可通过 `CROSS=/path/to/csky-unknown-elf-` 覆盖 Makefile 的自动检测。

Windows Git Bash / CDS 工具链：

```bash
export PATH="$PWD/toolchain/MinGW/msys/1.0/bin:$PWD/toolchain/MinGW/csky-elfabiv2-tools/bin:$PATH"
make -C src BOARD=dm36
```

DM36 的 P25 trunk-following 依赖 `p25_tsbk` / `p25_trunking`；`p25` 子模块需在包含这些文件的 `a74450d` 或更新提交。此前的 `d87e52d` 缺少这些源文件，构建会报 `p25_trunking.h` 不存在或缺少 `p25_tsbk.o` 目标。

若 DM32 与 DM36 共用同一 `BUILD` 目录，切换 `BOARD` 前必须 `make clean`：`BOARD` 宏不在 `.d` 依赖里；也可像上例给 DM32 使用独立的 `BUILD=build_dm32`。

### 2.2 调试

```bash
py tools/debug/dm32dbg.py --port COM6 info
py tools/debug/dm32dbg.py --port COM6 fdr 0x00
py tools/debug/dm32dbg.py --port COM6 fda --save dm36.txt
py tools/debug/dm32dbg.py --port COM6 fdcdiff dm32cache.txt dm36.txt

py tools/debug/fkey.py star
py tools/debug/fkey.py hash
py tools/debug/fkey.py sk1
py tools/debug/fkey.py sk2
py tools/debug/fkey.py ptt

py tools/debug/fshot.py shot.png --scale 2
```

读 GPIO_EXT：

```bash
py tools/debug/dm32dbg.py --port COM6 mr 0x14020050 4 --width 4
py tools/debug/dm32dbg.py --port COM6 mr 0x14100050 4 --width 4
py tools/debug/dm32dbg.py --port COM6 mr 0x14110050 4 --width 4
```

换算：`pin = bank 起始 pin + bit 序号`；GPIO A/B/C 起始 pin 分别为 `0` / `32` / `64`。

## 3. DM36 独有文件标注清单

以下文件顶部保留原版权行：

```text
Copyright (C) 2026 Junqiang Shi, VA3BPF / BG8AM
```

下一行增加英文适配说明：

```text
DM36 adaptation by BG2LNY
```

Python 脚本保留 shebang 为第一行，版权/适配说明从第二行开始；Markdown 文件使用 HTML 注释。共享源码文件不在本清单内，也未因本次标注修改。

### 源码 / 头文件

- `src/board/board_dm36.h`
- `src/board/gps_stub.c`
- `src/board/dm36/trx_dm36.c`
- `src/board/dm36/uart2_dm36.c`
- `src/board/dm36/uart2_dm36.h`
- `src/board/dm36/bluetooth.c`
- `src/board/dm36/bluetooth.h`
- `src/board/dm36/bluetooth_menu.h`

### 文档

- `dm36/docs/dm36-porting.md`
- `dm36/docs/dm36-stock-firmware-analysis.md`
- `dm36/docs/dm36-stock-fd6818-writes.md`

### 调试工具

- `dm36/tools/debug/dm36_keyscan.py`
- `dm36/tools/debug/dm36_keywatch.py`
- `dm36/tools/debug/dm36_rfwatch.py`

## 4. 未解决问题汇总（2026-11-28）

按"是否可软件解决"分类，记录当前仍待处理的问题。

### 4.1 仍需实机验证 / 原厂固件对照

| 问题 | 证据 | 需要的实机操作 |
|---|---|---|
| **DM-36 FM 广播收音机** | RDA5807A 接收已实测可用；FD6818B 的 87–108 MHz 试验频段已移除 | 广播收听使用独立 RDA5807A；短波只测试 USB/LSB |

#### 4.1.1 "没人声、只有不大的白噪音"的成因（初次探测条件下的代码侧分析）

现象：进 FM 收音机，没有人声，只有音量不大的白噪音；调台时噪声不变。初次扫描所见 SDA 低电平是在 DM-32 pinmux、未使能广播芯片的条件下取得，不能证明芯片总线线网本身被拉低；后续原厂固件可正常收音，进一步说明应优先查 OpenDMR 的控制路径。

若广播芯片未被供电/使能或 I2C 仍未接通，芯片不会工作；此时听到的噪声可能来自 FD6818 鉴频路径，而不是 RDA5807。

1. 若 SDA 实际被拉低，`rda5807.c` 的 ACK 判定 `ack = !sda_read()` 会把低电平当作 ACK；但 `fm_broadcast_start()` 还会校验芯片 ID（`0x58xx`），读不到 ID 会拒绝启动。
2. 芯片未工作时，喇叭可能仍接在 FD6818 路径。模拟信道上 `audio_sw_fm = is_analog()` 为真，`audio_switch()` 把开关放在
   **FD6818 侧**，而 `radio_broadcast_amp(true)` 里 `rs.has_channel && !is_analog()` 为假，不做任何切换。
   FD6818 仍在原信道上、`0x47 = 0x6943`（鉴频），于是它的**鉴频白噪**直接进功放——这就是听到的"白噪音"。
   它的音量只由 `0x48`（旋钮）决定，所以"不大"；与调台无关（调的是不存在的 RDA5807）。
3. 数字信道上 `audio_sw_broadcast` 会先 `trx_dmr_af(false)`，噪声小一些，但也只说明这条路是干净的；
   没有芯片，两个信道都不可能有人声。

复测时须先确认 PTA25/26 的 IO mux 并使能 PTA29，再判断芯片 ID、SDA 状态与调台响应；旧结果不适用。

代码侧能做的（本轮已做，见 4.2 表新增项）：

- FM 收音机开启时**静音 FD6818 的 AF**（`0x47 = 0x6040`）并关音频开关通路，不再让鉴频底噪冒充收音机。
  这样无芯片时是**完全静音**，用户一眼能判断"没工作"，而不是误以为"有台但没声"。
- 启动时做芯片存在性检测（读 chip id，非 0x58xx 视为无芯片）：播错误音并退出界面，不再停在一个假收音机上。
- 若当前引脚/使能假设不成立，再依据新固件探测结果和 PCB 网络调整 `BOARD_PIN_FM_SDIO` / `BOARD_PIN_FM_SCLK`。

> 注意：以上历史分析是在旧 pinmux / 未使能广播芯片时形成的；旧扫描无应答不能证明 I2C 引脚错误。RadioFoundry DM-36 的引脚复用方案仍需实机验证，当前代码保留低有效使能，但未应用其 pinmux 覆盖。
| **蓝牙/LytLink 无应答** | UART2 寄存器可读写但硬件逻辑不工作（内部 loopback 失败）；原厂初始化序列已完整复现仍无效 | 量 UART2 TX/RX 引脚与模块供电 |
| **FM 音质偏尖** | 原始鉴频无去加重，属固有特性 | 用户决定暂接受，长期体验后再定 |
| **开头爆音** | 已从"很大"降到"小很多" | 用户决定长期体验后再定 |

### 4.2 已修复、待用户实机确认

| 问题 | 修复 | 验证状态 |
|---|---|---|
| 按键音无声 | `settings.audio_prompt_mode` 从 2(NO_KEY_BEEP) 改为 1(BEEP) 并保存 | GPIO 验证：`sound_play(SOUND_KEY)` 后 SW/AMP 都置 1；待听感确认 |
| 音量 0 时收音机/按键音被误关 | 删除 `rx_volume_audible()` 门控，恢复 DM32 原始功放逻辑 | GPIO 验证通过；待听感确认 |
| 开机音量不随旋钮 | 首次读数生效 + ADC 连续两次一致才采用 | 待用户把旋钮放中间位置开机验证 |
| 蓝牙互联菜单无图标 | 新增 `ICONS_BLUETOOTH`（标准蓝牙符文） | 已刷入；用户确认图标完成 |

### 4.2.1 音频开关极性反了（开机音/键音/切信道/数字接收爆声的共同根因，2026-11-28 17:20）

- 现象：开机音变成轻微莎莎声、切信道是爆声而不是按键音、数字模式一收就爆。
- 根因：`BOARD_AUDIO_SW_FM_HIGH 0` 让 `PIN_AUDIO_SW` **恒为低**。DM36 的开关极性与 DM-32 相反
  （低 = FD6818 的 AF 输出，高 = 基带 PCM/DAC）：
  - 提示音（开机旋律、按键音）走基带 DAC → 恒低时喇叭仍挂在 FD6818，只有莎莎声；
  - 切信道时 FD6818 重调谐的瞬态直接进喇叭 → 爆声，本该有的按键音听不到；
  - 数字模式 `0x47 = 0x6943` 把原始鉴频送到 AF，恒低时这段原始基带直接上喇叭 → 接收爆声。
- 修复：`hw.h` 新增 `BOARD_AUDIO_SW_INVERTED` 与 `PIN_AUDIO_SW_FD6818(on)`；`audio_switch()` 用该宏取电平；
  `board_dm36.h` 设 `BOARD_AUDIO_SW_INVERTED 1`（FM/广播 → 低，数字/提示音 → 高）；
  `radio_init()` 的初始电平改为基带侧，避免上电瞬间的 FD6818 噪声。DM32 表达式不变。
- 教训：4.4 里"按键音不是开关 GPIO 问题"只在**开关极性正确**的前提下成立；极性错了，GPIO 翻转再多也听不到。

### 4.3 待实机逐项验证（清单 1.1 / 1.2）

- 合成器 lock、芯片 ID、数字模式收发（清单 1.1）。
- `*`/`#` 在各页面是否生效、方向正确（清单 1.2）。
- CPS 蓝牙透传：需蓝牙模块先能工作（4.1 未解决）。

### 4.4 本轮已排除的假设（避免重复排查）

- UART2 不是基址错误：原厂发送函数 `0x61a2c` 用的就是 `0x14090000`。
- UART2 不是波特率错误：DLL 正确写 45（115200 @ 84MHz）。
- UART2 不是 IER/中断问题：IER=5 试过，loopback 仍失败。
- UART2 不是引脚复用/PIC 问题：完整复现原厂 `0x1c968` 仍失败。
- 收音机不是功放门控问题：门控已恢复，功放 GPIO 能开。
- 按键音不是功放/开关 GPIO 问题：GPIO 切换正确，是设置项值。

## 5. 调试工具与复核命令

见第 2 节。本轮新增的原厂固件分析在 `dm36/docs/dm36-stock-firmware-analysis.md` 9.6 节。

### 4.5 蓝牙逆向的重要纠错（2026-11-28 晚）

- 原厂 `0x619ec` 里的参数 **350 / 48 / 130 / 144 都不是 GPIO 引脚号**，而是内部命令码。
  GPIO 只有 0-95，130 已超范围；调试时把 130 当 pin 操作只是 `130 & 31 = 2` 的巧合。
- 原厂 UART2 初始化 `0x1c96a` 的引脚复用已补进 `uart2_init()`：
  `IO_DIPLEX0 &= 0xFFFE1FFF`、`REG(0x17000078) = (v & ~0xFF00) | 0x2100`。
  build 20261128153908 验证开机后 `IO_DIPLEX0=0xFFFE1D80`、`0x17000078=0x3F3E213C`。
- 但模块仍无应答 → 供电/使能时序未找到，需实机测量。
- **调试教训**：符号地址会随重编译变化，`audio_prompt_mode` 曾因硬编码旧地址 `0x3cfab` 改错，
  正确地址由当前 ELF 的 `nm settings` 动态计算（本轮 `0x3ce40+95=0x3ce9f`）。
