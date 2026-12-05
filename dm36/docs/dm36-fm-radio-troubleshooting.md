# DM-36 FM 广播收音机（87-108MHz）无声排查文档

> 更新：2026-12-05（含原厂固件反汇编提取结果）
> 芯片：RDA5807A（RDA5807M）
> 原厂固件：`E:\peng\C7000_DM36_NRFB_026_20261012.bin`（886436 字节，版本 NRFB.026）
> 结论：芯片硬件确定正常（原厂固件 FM 全功能正常），**根因已锁定为 I2C 的 SDA 驱动方式 + I2C 地址**。

---

## 1. 问题概述

DM-36 刷入 OpenDMR 固件后，FM 广播收音机完全无声：界面能打开、能调频率、能搜索，但收不到台、无任何声音；刷回原厂固件 FM 一切正常。

---

## 2. 关键前提

| 事实 | 结论 |
|---|---|
| 原厂固件 FM 全功能正常 | 芯片、供电、使能、SDIO/SCL 接线、天线**硬件都正确** |
| OpenDMR 固件 FM 无声 | 问题**不是硬件**，是**本固件的 I2C 软件实现**与原厂不符 |
| 界面能操作、无声音 | 芯片未被正确驱动（I2C 探测失败） |

---

## 3. 完整链路与短路点

### 3.1 硬件链路

```
RDA5807A 芯片
 ├─ I2C：SDIO(pin25=0x19) / SCLK(pin26=0x1A)，软件位敲 GPIO
 ├─ 使能脚：pin29=0x1D，低有效
 └─ 音频输出 ──▶ 音频开关(FD6818/广播侧) ──▶ 功放 ──▶ 喇叭
```

### 3.2 软件启动流程与短路点

`src/services/fm_broadcast.c` `fm_broadcast_start()`：

```c
if (!chip_read(REG_CHIPID, &id) || ((id & 0xFF00) != 0x5800)) {
    fm_receiver_enable(false);
    return false;                 // ← 读不到 0x58xx 直接返回
}
```

随后 `fm_broadcast_pause(false)` 里 `if (!is_on) return;`，功放永不开 → 完全无声。UI（`fm_radio.c`）只弹错误通知。

**根因链条：I2C 读芯片 ID 失败 → 启动短路 → 功放不开 → 无声。**

---

## 4. 原厂固件反汇编提取结果（决定性证据）

反汇编：`dm36/docs/_stock_nrfb026.dis`（objdump，`--adjust-vma=0x03000000`）。提取脚本：`dm36/tools/debug/dm36_pinmux_scan.py`。

### 4.1 FM 引脚：与 OpenDMR 现配置完全一致，无需改

| 引脚 | 原厂 GPIO | OpenDMR | 结论 |
|---|---|---|---|
| SDIO/SDA | pin 25 (0x19) | 0x19 | ✓ 一致 |
| SCLK/SCL | pin 26 (0x1A) | 0x1A | ✓ 一致 |
| 使能 | pin 29 (0x1D)，低有效 | 0x1D | ✓ 一致 |

证据（反汇编 VMA）：SDA 读前 `0x305bcf2` `bclri r2,25`（释放）、写后 `0x305bd5a` `bseti r2,25`（驱动）；SCLK `0x305bc90` `movi r6,26`；使能开机 `0x305becc` 置低。

### 4.2 ★ 根因一：SDA 高电平的驱动方式不同

| | 原厂固件 | OpenDMR `rda5807.c` |
|---|---|---|
| 写数据位=1 | **主动驱动高**（DDR=1，输出高） | `sda_high()` = `gpio_input()` **释放、靠上拉** |
| 读数据/ACK | 释放（DDR=0，输入） | 释放（`gpio_input()`） |

原厂写数据时 DDR bit25 保持 1（主动驱动高低），仅读字节时清 DDR bit25 变输入。

OpenDMR 的 `sda_high()` 用 `gpio_input(PIN_SDIO)` 释放，**写数据的高位完全依赖外部上拉电阻**。DM-36 上 SDA 上拉若失效/未接，则写地址和数据的高位全被拉成 0 → 芯片收不到正确地址 → 无应答 → 读 ID 得到 0x0000。

这解释了 [fm_broadcast.c L333](file:///e:/peng/OpenDMR/src/services/fm_broadcast.c#L333) 注释记录的"SDA 被拉低、写操作假 ACK"现象，也解释了"芯片硬件正常、原厂正常、OpenDMR 无声"。

### 4.3 ★ 根因二：I2C 访问模式与器件地址不同

| | 原厂固件 | OpenDMR `rda5807.c` |
|---|---|---|
| 访问模式 | **顺序访问**（寄存器从 0x02 起连续写） | 随机访问（先写寄存器号） |
| 器件地址 | **0x10**（写 0x20 / 读 0x21） | 0x11（写 0x22 / 读 0x23） |

证据：`0x305bce2` `movi r0,32`(0x20)、`0x305bd6e` `movi r0,33`(0x21)。

### 4.4 RDA5807 寄存器初始化差异（非无声根因，仅记录）

| 寄存器 | 原厂 | OpenDMR |
|---|---|---|
| CTRL(0x02) 上电 | 0xC001（无 RDS/无 NEW_METHOD） | 0xC00D（带 RDS） |
| CTRL(0x02) 关机 | 0x8000 | 0x0000 |
| CHANNEL(0x03) | 76–108MHz / 50kHz 步进 | 87–108MHz / 100kHz |
| VOLUME(0x05) | 镜像 buf 低 4 位 | 0x8880 |

频段/功能差异，不导致"无声"。

---

## 5. 根因锁定

**主因：SDA 高电平靠上拉释放（§4.2）。** DM-36 上 SDA 上拉失效时，OpenDMR 的位敲 I2C 写数据高位全部丢失，芯片无应答。

**次因：I2C 器件地址用 0x11，原厂用 0x10（§4.3）。** 需一并验证/修正。

两者都指向 `src/drivers/rda5807.c` 的 I2C 实现。

---

## 6. 修复方案（按优先级）

### 6.1 修复 SDA 驱动方式（主）

`src/drivers/rda5807.c`：把"写数据位=1"与"读数据/ACK"两种"高"分开：

```c
static void sda_high(void)      // 写数据位=1：主动驱动高（不依赖上拉）
{
    gpio_output(PIN_SDIO, true);
}
static void sda_release(void)   // 读数据/ACK：释放为输入
{
    gpio_input(PIN_SDIO);
}
```

改 `i2c_write_byte`：数据位=1 走 `sda_high()`，ACK 读取前用 `sda_release()`；
改 `i2c_read_byte`：读数据前用 `sda_release()`；
`i2c_start`/`i2c_stop` 的 SDA 高也改用主动驱动或保持释放需按原厂时序核对。

### 6.2 修正 I2C 地址为 0x10（次）

若 6.1 修复后仍无应答，把 `ADDRESS_RANDOM` 从 0x11 改为 0x10，并改为顺序访问模式（寄存器从 0x02 连续写，参考 §4.4 原厂序列）。注意顺序访问与随机访问的读寄存器字节逻辑不同。

### 6.3 保留项（已确认无需改）

- FM 三引脚（0x19/0x1A/0x1D）与使能极性：与 OpenDMR 一致，不改。
- pinmux：原厂不写 IO_DIPLEX0 的 bit25/26/29，说明这三位复位默认即 GPIO，与 DM-32 继承值一致，不改。

---

## 7. 排查步骤（回溯，供后续复核）

1. **反汇编原厂固件**：`py dm36/tools/debug/dm36_pinmux_scan.py`（或 objdump 命令见 `docs/dm36-stock-firmware-analysis.md` §1.1），定位 FM I2C 例程（VMA 0x305bb78~0x305bf8c 一带）。
2. **实机扫 pinmux**：`py tools/debug/dm36_pinmux_diff.py scan --bin <原厂.bin>`（扫描 IO_DIPLEX/GPIO DDR/IOMGR_REN 访问点）。
3. **硬件复核**（若软件修复无效）：示波器量 SDA 释放后是否被上拉；万用表量芯片 VDD。

---

## 8. 相关文件索引

| 文件 | 作用 |
|---|---|
| `src/drivers/rda5807.c` | RDA5807 I2C 位敲驱动（**待修复**） |
| `src/services/fm_broadcast.c` | FM 广播服务：启动/探测/调谐/RDS |
| `src/app/fm_radio.c` | FM 收音机界面 |
| `src/board/board_dm36.h` | DM-36 板级（FM_ENABLE 0x1D 等，**已确认正确**） |
| `src/board/board_dm32.h` | DM-32 板级（FM 引脚/pinmux，被继承） |
| `dm36/docs/_stock_nrfb026.dis` | 原厂固件反汇编（本次生成） |
| `dm36/tools/debug/dm36_pinmux_scan.py` | 原厂 pinmux 提取脚本（本次生成） |
| `tools/debug/dm36_pinmux_diff.py` | 实机/board 对照脚本 |

---

## 9. 一句话总结

FM 引脚和使能脚**硬件/软件都对**（0x19/0x1A/0x1D），问题在 `rda5807.c` 的 I2C 软件实现：**SDA 高电平用"释放靠上拉"而非原厂的"主动驱动高"**（主因），以及**器件地址用 0x11 而非原厂的 0x10**（次因）。修复 §6.1/§6.2 即可。
