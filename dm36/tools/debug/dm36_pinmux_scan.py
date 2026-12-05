import re, sys

# Targets: (name, base, offset)
targets = {
    (0x11000000, 0x34): 'IO_DIPLEX0',
    (0x11000000, 0x38): 'IO_DIPLEX1',
    (0x11000000, 0x3c): 'IO_DIPLEX2',
    (0x11000000, 0x40): 'IOMGR_REN0',
    (0x11000000, 0x44): 'IOMGR_REN1',
    (0x11000000, 0x48): 'IOMGR_REN2',
    (0x14020000, 0x00): 'GPIOA_DR',
    (0x14020000, 0x04): 'GPIOA_DDR',
    (0x14100000, 0x00): 'GPIOB_DR',
    (0x14100000, 0x04): 'GPIOB_DDR',
    (0x14110000, 0x00): 'GPIOC_DR',
    (0x14110000, 0x04): 'GPIOC_DDR',
}

# Register values tracking: register name -> known constant (int) or None
# We track a small set of "interesting" registers.
def parse_imm(tok):
    tok = tok.strip().rstrip(',')
    if tok.startswith('0x') or tok.startswith('0X'):
        return int(tok, 16)
    try:
        return int(tok)
    except:
        return None

path = sys.argv[1]
lines = open(path, encoding='utf-8-sig').read().splitlines()

# We'll do a simple linear scan with a register-state tracker.
regs = {}  # name -> int (constant) if known

def reset_regs():
    for r in ['r0','r1','r2','r3','r4','r5','r6','r7','r8','r9','r10','r11','r12','r13','r14','r15']:
        regs[r] = None

results = []
vma = None
for ln in lines:
    m = re.match(r'\s*([0-9a-fA-F]+):\s+([0-9a-fA-F]+)\s+(.*)$', ln)
    if not m:
        continue
    addr = int(m.group(1), 16)
    code = m.group(2)
    rest = m.group(3).strip()
    # parse instruction: opcode + operands (may include comment)
    rest = re.sub(r'\s*//.*$', '', rest)
    parts = rest.split()
    if not parts:
        continue
    op = parts[0]
    ops = parts[1:]
    # join operands but keep tokens; operands are comma-separated like "r2, (r3, 0x38)"
    # We'll handle common patterns.
    def operand_tokens():
        return ops

    # Track simple constant assignment
    if op in ('movi',):
        # movi rd, imm
        if len(ops) >= 2:
            rd = ops[0].rstrip(',')
            v = parse_imm(ops[1])
            regs[rd] = v
        continue
    if op == 'movih':
        if len(ops) >= 2:
            rd = ops[0].rstrip(',')
            v = parse_imm(ops[1])
            regs[rd] = (v << 16) if v is not None else None
        continue
    if op in ('lsli', 'lsri', 'rotli', 'rotri'):
        # rd, rs, imm  OR rd, rd, imm
        if len(ops) >= 3:
            rd = ops[0].rstrip(',')
            rs = ops[1].rstrip(',')
            imm = parse_imm(ops[2])
            if imm is not None and regs.get(rs) is not None:
                base = regs[rs]
                if op == 'lsli': regs[rd] = (base << imm) & 0xFFFFFFFF
                elif op == 'lsri': regs[rd] = (base >> imm) & 0xFFFFFFFF
                elif op == 'rotli': regs[rd] = ((base << imm) | (base >> (32-imm))) & 0xFFFFFFFF
                elif op == 'rotri': regs[rd] = ((base >> imm) | (base << (32-imm))) & 0xFFFFFFFF
            else:
                regs[rd] = None
        continue
    if op in ('ori',):
        # ori rd, rs, imm (or ori rd, rd, imm)
        if len(ops) >= 3:
            rd = ops[0].rstrip(',')
            rs = ops[1].rstrip(',')
            imm = parse_imm(ops[2])
            if regs.get(rs) is not None and imm is not None:
                regs[rd] = (regs[rs] | imm) & 0xFFFFFFFF
            else:
                regs[rd] = None
        continue
    if op in ('addi',):
        if len(ops) >= 3:
            rd = ops[0].rstrip(',')
            rs = ops[1].rstrip(',')
            imm = parse_imm(ops[2])
            if regs.get(rs) is not None and imm is not None:
                regs[rd] = (regs[rs] + imm) & 0xFFFFFFFF
            else:
                regs[rd] = None
        continue
    if op in ('subi',):
        if len(ops) >= 3:
            rd = ops[0].rstrip(',')
            rs = ops[1].rstrip(',')
            imm = parse_imm(ops[2])
            if regs.get(rs) is not None and imm is not None:
                regs[rd] = (regs[rs] - imm) & 0xFFFFFFFF
            else:
                regs[rd] = None
        continue
    if op in ('lrw',):
        # lrw rd, literal_addr  -> value unknown (from pool), mark None
        if len(ops) >= 2:
            rd = ops[0].rstrip(',')
            regs[rd] = None
        continue
    if op in ('mov',):
        if len(ops) >= 2:
            rd = ops[0].rstrip(',')
            rs = ops[1].rstrip(',')
            regs[rd] = regs.get(rs)
        continue
    if op in ('ld.w', 'ld.b', 'ld.h', 'ldr.w', 'ldr.b', 'ldr.h', 'ld.d', 'ld.bs', 'ld.hs', 'ldd'):
        # load from memory: rd becomes unknown
        if len(ops) >= 2:
            rd = ops[0].rstrip(',')
            regs[rd] = None
        continue
    if op == 'st.w':
        # st.w rs, (rb, off)  -> find base and offset
        # ops example: ['r2,', '(r3,', '0x38)']
        s = ' '.join(ops)
        m2 = re.match(r'(r\d+)\s*,\s*\((\w+)\s*,\s*([^)]+)\)', s)
        if m2:
            rs = m2.group(1)
            rb = m2.group(2)
            off_tok = m2.group(3).strip()
            off = parse_imm(off_tok)
            if off is None:
                continue
            base = regs.get(rb)
            if base is None:
                continue
            key = (base, off)
            if key in targets:
                val = regs.get(rs)
                valstr = ('0x%08X' % val) if val is not None else '?'
                results.append((addr, targets[key], valstr, rs, ln))
        continue
    # any other instruction that writes rd: mark rd unknown
    # (conservative: most ALU ops write rd)
    # We'll mark rd unknown for common write ops
    if op in ('and','or','xor','addu','subu','lsl','lsr','asr','asri','zext','sext','ins','andn','nor','not','notu','clr','set','bclri','bseti','btsti','ixw','inct','incf','decf','deci','mult','mults','divu','divs','abs','neg','cplr','revb','revh','ff1','add','sub','bmaski','asr ','lsl '):
        if len(ops) >= 2:
            rd = ops[0].rstrip(',')
            regs[rd] = None
        continue
    if op in ('bseti','bclri','btsti'):
        # rd (reg), bit -> rd modified unknown
        if len(ops) >= 2:
            rd = ops[0].rstrip(',')
            # bseti rd, imm  or bseti rd, bit (imm)
            # rd may be reg or (reg, off)
            regs[rd] = None
        continue
    # other: also try marking first operand unknown (register ops)
    if ops and re.match(r'r\d+$', ops[0].rstrip(',')):
        # instruction writes first register - mark unknown unless it's a branch/cmp
        if op not in ('cmpne','cmpnei','cmphs','cmphsi','cmplt','cmplti','bt','bf','bez','bnez','bnez','blz','bhz','br','jmp','jsr','bsr','rte','push','pop','bkpt','cps','wait','stop','sync','mvc','mvtc','decne','decgt','decle','nop','tst','tstb','cmp','cmphs','cmphsi','cmpne','cmpnei','btsti','lrw','bkpt'):
            regs[ops[0].rstrip(',')] = None
    # ignore branch/cmp/control

for r in results:
    print('%08X  %-11s = %s    (%s)' % (r[0], r[1], r[2], r[3]))
