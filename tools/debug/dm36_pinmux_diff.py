#!/usr/bin/env python3
"""DM-36 原厂固件 GPIO/pinmux dump 对照脚本。

排查 FM 收音机（RDA5807A）无声：芯片硬件确定正常（原厂固件 FM 全功能正常），问题在本固件的
引脚复用 / GPIO 方向 / 使能 / 上拉配置。这些值当前继承 DM-32（board_dm32.h），从未在 DM-36 实测。

本脚本三件事：
  1. board  —— 解析 board_dm32.h / board_dm36.h 的 pinmux 相关宏，并对 FM 三个引脚
              （SDIO=0x19 / SCLK=0x1A / ENABLE=0x1D）做 bit 级分析：当前被配成 GPIO 还是特殊功能、
              输入还是输出、上拉是否使能。
  2. scan   —— 反汇编原厂固件（objdump），扫描对 IO_DIPLEX0/1/2、GPIOA/B/C DDR/DR、IOMGR_REN0/1/2
              的访问点，打印 VMA + 反汇编上下文，供人工提取原厂真实初值。
  3. diff   —— 读一个已提取的 dump 文件（"ADDR=value" 每行，如 fda/fdcdiff 的格式），与 board 值逐项对比。

用法（参照 docs/dm36-stock-firmware-analysis.md §1.1）：
  py tools/debug/dm36_pinmux_diff.py board
  py tools/debug/dm36_pinmux_diff.py scan [--bin <原厂.bin>] [--context 6]
  py tools/debug/dm36_pinmux_diff.py diff <dump.txt>

依赖：csky objdump（scan 需要），原厂固件 .bin（scan 需要）。
"""
import argparse
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))

OBJDUMP = os.path.join(ROOT, 'toolchain', 'MinGW', 'csky-elf-noneabiv2-tools', 'bin',
                       'csky-elf-noneabiv2-objdump.exe')
STOCK_BIN = r'C:\Users\Administrator\Desktop\36\dm36-program-20261125-1933.bin'
VMA = 0x03000000  # --adjust-vma：文件偏移 = VMA - 0x03000000

# 目标寄存器：宏名 -> (物理地址, 说明)
REGISTERS = [
    ('IO_DIPLEX0', 0x11000034, '引脚复用 0'),
    ('IO_DIPLEX1', 0x11000038, '引脚复用 1'),
    ('IO_DIPLEX2', 0x1100003C, '引脚复用 2'),
    ('IOMGR_REN0', 0x11000040, '上拉/下拉使能 0'),
    ('IOMGR_REN1', 0x11000044, '上拉/下拉使能 1'),
    ('IOMGR_REN2', 0x11000048, '上拉/下拉使能 2'),
    ('GPIOA_DR',   0x14020000, 'GPIOA 数据'),
    ('GPIOA_DDR',  0x14020004, 'GPIOA 方向'),
    ('GPIOB_DR',   0x14100000, 'GPIOB 数据'),
    ('GPIOB_DDR',  0x14100004, 'GPIOB 方向'),
    ('GPIOC_DR',   0x14110000, 'GPIOC 数据'),
    ('GPIOC_DDR',  0x14110004, 'GPIOC 方向'),
]

# FM 收音机相关引脚（DM-36 继承 DM-32；ENABLE 来自 RadioFoundry 板图，未实测）
# 每个：名称, GPIO 寄存器组(A/B/C), pin 号, 该组内的 bit 位, 来源
FM_PINS = [
    ('FM_SDIO',   'A', 0x19, 25, 'BOARD_PIN_FM_SDIO'),
    ('FM_SCLK',   'A', 0x1A, 26, 'BOARD_PIN_FM_SCLK'),
    ('FM_ENABLE', 'A', 0x1D, 29, 'BOARD_PIN_FM_ENABLE'),
]

# board_dm32.h 里需要解析的 pinmux 宏 -> (所属寄存器, 是 DDR 还是 REN 还是 DIPLEX)
BOARD_MACROS = [
    ('BOARD_IO_DIPLEX0', 'DIPLEX', 0),
    ('BOARD_IO_DIPLEX1', 'DIPLEX', 1),
    ('BOARD_IO_DIPLEX2', 'DIPLEX', 2),
    ('BOARD_GPIOA_DDR',  'DDR', 'A'),
    ('BOARD_GPIOB_DDR',  'DDR', 'B'),
    ('BOARD_GPIOC_DDR',  'DDR', 'C'),
    ('BOARD_GPIOA_DR_SET', 'DR', 'A'),
    ('BOARD_GPIOB_DR_SET', 'DR', 'B'),
    ('BOARD_GPIOC_DR_SET', 'DR', 'C'),
    ('BOARD_IOMGR_REN0', 'REN', 0),
    ('BOARD_IOMGR_REN1', 'REN', 1),
    ('BOARD_IOMGR_REN2', 'REN', 2),
]


def parse_board_macros():
    """从 board_dm32.h 解析 pinmux 相关宏，返回 {宏名: int}。"""
    path = os.path.join(ROOT, 'src', 'board', 'board_dm32.h')
    macros = {}
    want = {m[0] for m in BOARD_MACROS}
    rx = re.compile(r'^\s*#define\s+(\w+)\s+(0x[0-9A-Fa-f]+)\s*U?L?\s*$')
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = rx.match(line)
            if m and m.group(1) in want:
                macros[m.group(1)] = int(m.group(2), 16)
    return macros


def bit_is(value, bit):
    return ((value >> bit) & 1) == 1


def fmt_hex(v):
    return '0x%08X' % (v & 0xFFFFFFFF)


def cmd_board(macros):
    print('== 板级 pinmux 宏（继承 DM-32，DM-36 未覆写）==')
    for name, _kind, _idx in BOARD_MACROS:
        print('  %-22s %s' % (name, fmt_hex(macros.get(name, 0))))

    print('\n== FM 引脚 bit 级分析（OpenDMR 当前配置）==')
    diplex = {
        0: macros.get('BOARD_IO_DIPLEX0', 0),
        1: macros.get('BOARD_IO_DIPLEX1', 0),
        2: macros.get('BOARD_IO_DIPLEX2', 0),
    }
    ddr = {'A': macros.get('BOARD_GPIOA_DDR', 0),
           'B': macros.get('BOARD_GPIOB_DDR', 0),
           'C': macros.get('BOARD_GPIOC_DDR', 0)}
    ren = {0: macros.get('BOARD_IOMGR_REN0', 0),
           1: macros.get('BOARD_IOMGR_REN1', 0),
           2: macros.get('BOARD_IOMGR_REN2', 0)}

    # IO_DIPLEX 的 bit：1 = GPIO，0 = 特殊功能（hw.h 注释）
    # IOMGR_REN 的 bit：1 = 使能上拉/下拉（具体上下拉由 IOMGR 其它位决定，此处只报"已使能"）
    group_idx = {'A': 0, 'B': 1, 'C': 2}
    print('  %-10s %-7s %-8s %-8s %s' % ('引脚', 'pin', '复用', '方向', '上拉'))
    for name, group, pin, bit, src in FM_PINS:
        gi = group_idx[group]
        dip = diplex[gi]
        d = ddr[group]
        r = ren[gi]
        mux = 'GPIO' if bit_is(dip, bit) else '特殊功能'
        direction = '输出' if bit_is(d, bit) else '输入'
        pull = '使能' if bit_is(r, bit) else '禁用'
        print('  %-10s %-7s %-8s %-8s %s   (%s)' % (name, '0x%02X' % pin, mux, direction, pull, src))

    print('\n注意：'
          'SDA 高电平靠 gpio_input() 释放 + 外部上拉（rda5807.c）。'
          '若 SDA 显示"禁用"上拉或"特殊功能"，即为无声的可疑点。')


def disassemble(bin_path, dis_path=None):
    """反汇编原厂固件，返回文本行列表。"""
    if not os.path.exists(OBJDUMP):
        sys.exit('找不到 objdump：%s' % OBJDUMP)
    if not os.path.exists(bin_path):
        sys.exit('找不到原厂固件：%s\n（默认路径来自 stock-firmware-analysis.md，可用 --bin 覆盖）' % bin_path)
    cmd = [OBJDUMP, '-D', '-b', 'binary', '-m', 'csky', '--adjust-vma=0x%x' % VMA, bin_path]
    r = subprocess.run(cmd, capture_output=True)
    if r.returncode != 0:
        sys.exit('objdump 失败：%s' % r.stderr.decode(errors='replace'))
    text = r.stdout.decode('utf-8', errors='replace')
    if dis_path:
        with open(dis_path, 'w', encoding='utf-8') as f:
            f.write(text)
        print('反汇编已保存到', dis_path)
    return text.splitlines()


def cmd_scan(bin_path, context):
    lines = disassemble(bin_path)
    # 每个目标寄存器地址的十六进制串（无 0x 前缀，兼容 objdump 的各种格式）
    needles = {('%07x' % addr): name for name, addr, _desc in REGISTERS}
    needles.update({('0x%07x' % addr): name for name, addr, _desc in REGISTERS})
    needles.update({('%08x' % addr): name for name, addr, _desc in REGISTERS})

    print('== 原厂固件 GPIO/pinmux 寄存器访问点 ==')
    seen = set()
    for i, line in enumerate(lines):
        low = line.lower()
        for needle, name in needles.items():
            if needle in low:
                key = (name, i)
                if key in seen:
                    continue
                seen.add(key)
                lo = max(0, i - context)
                hi = min(len(lines), i + context + 1)
                print('\n--- %s (%s) @ 反汇编行 %d ---' % (name, needle, i))
                for j in range(lo, hi):
                    marker = '>>>' if j == i else '   '
                    print('%s %s' % (marker, lines[j]))
                break
    if not seen:
        print('（未找到任何访问点：检查 --bin 路径，或 objdump 输出的地址格式）')
    print('\n提示：人工阅读上面上下文，识别对寄存器的写入立即数（movi/lrw + stw，或读-改-写 and/or）。'
          '注意 16 位半字交换与 lsli 移位（stock-firmware-analysis.md §1.1/1.2）。')


def read_dump(path):
    out = {}
    rx = re.compile(r'^\s*(0x)?([0-9A-Fa-f]+)\s*[=:\s]\s*(0x)?([0-9A-Fa-f]+)')
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = rx.match(line)
            if m:
                out[int(m.group(2), 16)] = int(m.group(4), 16)
    return out


def cmd_diff(dump_path, macros):
    dump = read_dump(dump_path)
    # 建立 物理地址 -> 宏名/值 的对照
    print('== dump 与 board 值对照 ==')
    print('%-12s %-12s %-12s %s' % ('寄存器', 'dump', 'board', '状态'))
    for name, addr, desc in REGISTERS:
        macro = 'BOARD_' + name
        board = macros.get(macro)
        if board is None:
            # 例如 GPIOA_DR 没有直接宏，用 DR_SET 表示"上电置位"，不是完整初值
            continue
        dv = dump.get(addr)
        if dv is None:
            print('%-12s %-12s %-12s %s' % (name, '----', fmt_hex(board), 'dump 未提供'))
            continue
        match = (dv == board)
        print('%-12s %-12s %-12s %s' % (name, fmt_hex(dv), fmt_hex(board),
                                         '相同' if match else '*** 不同 ***'))
    print('\n注：board 值来自 board_dm32.h（DM-36 继承）。'
          '凡标"*** 不同 ***"的，即以原厂 dump 为准需在 board_dm36.h 覆写的项。')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)

    sub.add_parser('board')

    s = sub.add_parser('scan')
    s.add_argument('--bin', default=STOCK_BIN)
    s.add_argument('--context', type=int, default=6)
    s.add_argument('--save', help='把反汇编另存为文件（默认只打印，不落盘）')

    s = sub.add_parser('diff')
    s.add_argument('dump')

    args = ap.parse_args()
    macros = parse_board_macros()

    if args.cmd == 'board':
        cmd_board(macros)
    elif args.cmd == 'scan':
        cmd_scan(args.bin, args.context)
    elif args.cmd == 'diff':
        cmd_diff(args.dump, macros)


if __name__ == '__main__':
    sys.exit(main())
