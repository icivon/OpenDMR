深度分析完成。我把数字接收的完整信号链逐级拆开，追到"不说话也有噪声"的具体环节。

## 一、数字接收信号链与噪声逐级定位

```
RF → FD6818B 鉴频(0x47=0x6943) → 基带ADC → 4FSK软解调 → PCM → codec DAC(GCR_DACL) → 音频开关 → 功放 → 喇叭
```

底噪只可能来自三个"持续存在"的环节，我逐一排除：

| 环节 | 是否随语音变化 | 能否解释"不说话也有" |
|---|---|---|
| 软解码器输出（PCM） | **随说话内容变**，静默时是零 | ❌ 排除（你说的是持续背景声） |
| codec DAC 本底（`GCR_DACL` 放大） | 不随内容变，静默帧也输出 | ✅ **能** |
| FD6818 鉴频经共享节点串扰（`0x6943` 常开） | 不随内容变，持续 | ✅ **能** |

所以锁定两个候选，且**两者的机制都能从代码精确解释**。

## 二、深层根因 A：`GCR_DACL` 用了偏高且未适配的校准增益

这是最可能的主因，因为它有两层问题叠加：

**第 1 层 —— 校准增益绝对值偏高**：[factory_cal.c L252-L260](file:///e:/peng/OpenDMR/src/services/factory_cal.c#L252-L260) 里数字 RX 电平默认 `39` → 换算 **+8 dB**，再经 `BOARD_RX_DAC_ATTENUATION_DB=6` 减 6 → **+2 dB**。`GCR_DACL` 是 codec 的 **DAC line-out 增益**，同时放大信号和 DAC 热噪/量化噪声。+2 dB 下底噪仍可闻。而 [board_dm36.h L195-L197](file:///e:/peng/OpenDMR/src/board/board_dm36.h#L195-L197) 的注释记录了这个值曾被判定"hot"（aa65e8b 测量），后又因 8921047 回归。

**第 2 层 —— 校准字段偏移是 DM-32 的，DM-36 的 `rx_levels[1]` 可能根本读错**：[board_dm36.h L228](file:///e:/peng/OpenDMR/src/board/board_dm36.h#L228) 的 `TODO(DM36)` 明写 `src/services/factory_cal.c SEARCH_* / field offsets` 仍沿用 DM-32。也就是说 `cal.rx_levels[1]` 读到的很可能是 DM-32 偏移位置上的字节，而非 DM-36 的真实数字 DAC 校准值。若读到无效值就 fallback 到 `+8 dB` 默认——**即便 DM-36 真实校准是 0 dB 甚至负值，固件也按 +8 dB 放大**。

## 三、深层根因 B："不说话也有"的机制 —— 静默帧下 DAC 持续输出

[voice_play.c L250-L264](file:///e:/peng/OpenDMR/src/services/voice_play.c#L250-L264) 的状态机说明：数字通话中只要 `wanted`/`call_on` 为真，feed_task 就停在 `PLAY` 态，`write_block(true)` 每个 tick 写一块。对方不说话时 `voice_block()` 返回 false，[write_block L196-L205](file:///e:/peng/OpenDMR/src/services/voice_play.c#L196-L205) 把 `x[]` 当零写入（**静默 PCM**），功放保持开。

结论：**静默帧不等于功放关闭**，DAC 仍在按 +2 dB 增益输出，其本底噪声不随 PCM 内容变化——这就是"不说话也有"的精确机制。

## 四、深层根因 C（次选，待实机排除）：鉴频常开 + 共享节点

[board_dm36.h L184-L192](file:///e:/peng/OpenDMR/src/board/board_dm36.h#L184-L192) 明确：FD6818B 的 AF 输出与基带 beep 路径**共享喇叭节点**；且 `BOARD_BEEP_PATH_AF_OUT` 只对 `is_analog()` 静音，**数字模式 `0x47=0x6943` 从不静音**（一静音就断解码）。若该共享节点的开关隔离不是理想的（L90-L95 记录了反转前"数字通话原始鉴频出现在喇叭上"的历史），鉴频宽带噪声会持续串扰到数字语音上。

## 五、证据链小结

```
数字通话（对方不说话）：
  feed_task 停在 PLAY ──▶ write_block(静默零) ──▶ GCR_DACL=+2dB 持续输出 ──▶ 底噪持续
       ▲
       └─ GCR_DACL 来源 = 校准值(默认+8dB, 字段偏移可能读错) − 6dB 衰减
  + 可能的并行泄漏：0x47=0x6943 鉴频常开 → 共享节点串扰
```

## 六、验证与解决路线

**验证（免重编译，写频线在线操作）**——把 A/B 区分开：

```bash
# 数字信道、对方不说话时，静音鉴频，看沙沙是否消失
py tools/debug/dm32dbg.py --port COM6 fdw 0x47 0x6040
# 沙沙消失 → 是 B(泄漏)；不变 → 是 A(DAC底噪)。测完恢复：
py tools/debug/dm32dbg.py --port COM6 fdw 0x47 0x6943
```

同时在线改 DAC 增益（codec 0x1F）交叉验证：
```bash
py tools/debug/dm32dbg.py --port COM6 mw 0x11xxxxxx 0x82   # 需按 CODEC_BASE 实际地址，降几 dB 听变化
```

**修复（按根因）**：

1. **A（主）**：把 [board_dm36.h L198](file:///e:/peng/OpenDMR/src/board/board_dm36.h#L198) 的 `BOARD_RX_DAC_ATTENUATION_DB` 6→10，DAC 从 +2 dB 降到 −2 dB，底噪再降 4 dB。一行改动，重编译即可试。
2. **A 的根治**：为 DM-36 建独立的 `factory_cal` 字段偏移（从 DM-36 flash dump 读真实的 `rx_levels[1]`），消除"读错值 fallback +8dB"的隐患——这是 [board_dm36.h L228](file:///e:/peng/OpenDMR/src/board/board_dm36.h#L228) 早已标注的待办。
3. **B（次）**：若验证确认是鉴频泄漏，在数字模式"无解码进行时"才静音 `0x47`（需接一个"是否正在解码"的信号），有突发立即恢复，避免断同步。

我的判断：**主因是 A**。模拟接收的沙沙是另一条独立根因（`0x6943` 平鉴频无去加重，[board_dm36.h L58-L62](file:///e:/peng/OpenDMR/src/board/board_dm36.h#L58-L62)），与数字接收的底噪不是同一个源头——这正好解释了你看到的"模拟和数字都有噪声，但性质不同"。

要我现在先把第 1 项（6→10 dB）改好并编译吗？这是最省事、能立刻验证 A 假设的一步。