#!/usr/bin/env python3
"""relocate.py ROM CONFIG.json OUT [--ptrs FILE ...] [--off 0x200000]: move a cartridge game.

A Mega CD maps its BIOS at $000000, so a cartridge game loaded from disc must run elsewhere
(word RAM: $200000). This rewrites every absolute ROM address the game uses:
  - in code (the analyzer's instructions, seeded with CONFIG's traced entry points): absolute
    long operands ($xxxxxx.l: JSR/JMP/LEA/MOVE ...) and .l immediates that are ROM addresses;
  - in data: the longwords the tracer saw read as ROM addresses (PS_PTRS files, from play);
  - the vectors.
Absolute short (.w) references into the ROM cannot be rewritten in place and are listed.
Writes OUT.bin (the image to load at --off) and OUT.trapcart.md: a 4 MB test cartridge with the
relocated game at --off, its vectors at $000000 and the old range filled with ILLEGAL, so the
tracer's PS_TRAP shows every pointer the relocation missed (execution, reads or DMA there).
"""
import contextlib, io, json, os, re, sys
here = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(here, '..', 'recompiler'))
from analyze import GenesisROM, M68KAnalyzer   # noqa: E402

ABS_L = re.compile(r'\$([0-9a-fA-F]+)\.l')
ABS_W = re.compile(r'(?<![#\w])\$([0-9a-fA-F]+)\.w')
IMM = re.compile(r'#\$([0-9a-fA-F]+)')


def offset_table(rom, t, n):
    """t starts a table of word offsets from t (sprite mappings, animation scripts): first word
    even and small, every entry even and inside a plausible span. Returns its end or None."""
    if t & 1 or not (0x200 <= t < n - 2):
        return None
    w0 = int.from_bytes(rom[t:t + 2], 'big')
    if not (2 <= w0 <= 0x400) or w0 & 1:
        return None
    offs = [int.from_bytes(rom[t + 2 * i:t + 2 * i + 2], 'big') for i in range(w0 // 2)]
    if not all(not o & 1 and w0 <= o < 0x4000 for o in offs):
        return None
    return min(t + max(offs) + 0x100, n)


def main():
    args = sys.argv[1:]
    off = int(args[args.index('--off') + 1], 0) if '--off' in args else 0x200000
    # --map LO-HI=NEW[,...]: ROM ranges and where they go (default: the whole ROM at --off).
    # Unmapped addresses are left as they are (the trap cartridge catches their use).
    regions = []
    if '--map' in args:
        for r in args[args.index('--map') + 1].split(','):
            rng, new = r.split('=')
            lo, hi = (int(x, 16) for x in rng.split('-'))
            regions.append((lo, hi, int(new, 16)))
    blobs = []                                    # --blob NEW=FILE: code/data at a new address
    for i, a in enumerate(args):                  # (free space in a region: helpers for patches)
        if a == '--blob':
            ad, fn = args[i + 1].split('=')
            blobs.append((int(ad, 16), open(fn, 'rb').read()))
    patches = []
    for i, a in enumerate(args):
        if a == '--patch':                        # ADDR=HEX (original address): game fixes, e.g. a
            ad, hx = args[i + 1].split('=')       # checksum branch that cannot hold once relocated
            patches.append((int(ad, 16), bytes.fromhex(hx)))
    ptr_files = [args[i + 1] for i, a in enumerate(args) if a == '--ptrs']
    exec_files = [args[i + 1] for i, a in enumerate(args) if a == '--exec']
    rom_path, cfg_path, out = args[0], args[1], args[2]
    rom = GenesisROM(rom_path)
    data = bytearray(rom.data)
    n = len(data)
    if not regions:
        regions = [(0, n, off)]

    # --keep LO-HI: a mapped range whose references keep their cartridge address (copied to its new place all the
    # same): art a DMA queue moves itself (dmaqueue_map.s: SHK's art banks - relocated to the virtual $0A0000 a
    # source there could not be told from SHK's own $0BA100 data, and Knuckles drew from the wrong one)
    keep = [tuple(int(x, 16) for x in args[i + 1].split('-')) for i, a in enumerate(args) if a == '--keep']

    def reloc(v):                                 # new address of ROM address v, None if unmapped
        if any(lo <= v < hi for lo, hi in keep):
            return None
        for lo, hi, new in regions:
            if lo <= v < hi:
                return new + (v - lo)
        return None
    an = M68KAnalyzer(rom)
    an.load_config(json.load(open(cfg_path)))
    with contextlib.redirect_stdout(io.StringIO()):
        an.analyze()

    # instructions that ran (tracer PS_ROMUSE bitmaps: exec half): only their operands are
    # rewritten - the analyzer also decodes data as code, and an operand there would be data
    executed, readdata = set(), bytearray(n // 8 + 1)
    for f in exec_files:
        raw = open(f, 'rb').read()
        h = len(raw) // 2                         # exec half, read half (an evidence ROM may be
        b = raw[:min(h, n // 8 + 1)]              # bigger: a lock-on dump)
        executed |= {i for i in range(0, min(n, len(b) * 8), 2) if b[i >> 3] >> (i & 7) & 1}
        for i, x in enumerate(raw[h:h + min(h, n // 8 + 1)]):
            readdata[i] |= x
    code_bytes = set()
    ran_bytes = set()                             # bytes of instructions that ran
    fixed, short_refs, imm_fixed, tables = 0, [], 0, 0
    PCREL = re.compile(r'\$([0-9a-fA-F]+)\(pc, [ad]\d\.[wl]\)')
    # a callback stored by move.l #CODE,... (an object's next routine, a timer's action): not
    # round (fixed-point speeds are: $18000) and an instruction starts there
    # (stored into an object field: (aN) or d(aN) - a score of 100000 = $186A0 goes elsewhere)
    #  or the address of a RAM jump stub (JMP $4EF9 at $FFF0-$FFFF: SHK's VBlank and HBlank
    #  handlers, $584 and $D10 - low ROM, below the round-constant cut)
    codeptr = lambda mn, v, ops='': (mn == 'move.l' and v in an.instructions and (
        (v >= 0x10000 and v & 0xFF and re.search(r',\s*((-?\$?[0-9a-f]*)\(a[0-6]\)|\$[bc][0-9a-f]{3}\.w)$', ops))
        or (v >= 0x200 and re.search(r',\s*\$fff[0-9a-f]\.w$', ops))))
    #  or an object slot by address ($FFB000-$FFCFFF: a character spawned on a restart)
    if executed:                                  # exact instruction starts: decode them directly
        import capstone
        md = capstone.Cs(capstone.CS_ARCH_M68K, capstone.CS_MODE_BIG_ENDIAN | capstone.CS_MODE_M68K_000)
        insns = {}
        for a in executed:
            for i in md.disasm(rom.data[a:a + 10], a):
                insns[a] = (i.mnemonic, i.op_str, i.size, bytes(i.bytes)); break
        # and the rest of every function that ran (paths a run did not take: the trap showed a
        # JSR at $00A1D0 that ran later), unless the analyzer's decode overlaps bytes read as data
        # --data LO-HI: data whatever the analyzer decoded there (a pointer table it read as code:
        # SH1's sound tables - their unread entries would be left unrelocated as 'operands')
        forced = [tuple(int(v, 16) for v in args[i + 1].split('-')) for i, x in enumerate(args) if x == '--data']
        isdata = lambda a, sz: (any(lo <= a < hi for lo, hi in forced)
                                or any(readdata[x >> 3] >> (x & 7) & 1 for x in range(a, a + sz)))
        for f in an.functions.values():
            ia = f.get('insn_addrs') or []
            if '--all-code' in args or any(x in executed for x in ia):   # --all-code: every function
                for x in ia:
                    if x not in insns and x in an.instructions and not isdata(x, an.instructions[x][2]):
                        insns[x] = an.instructions[x]
        # absolute calls/jumps/loads of code outside every known function (an object routine the
        # analyzer never reached): their target is an instruction - they are code too
        ABSCODE = re.compile(r'^\$([0-9a-f]+)\.l$')
        for x, ins in an.instructions.items():
            if x not in insns and ins[0] in ('jsr', 'jmp', 'lea', 'pea') and not isdata(x, ins[2]):
                t_ = ABSCODE.match(ins[1].split(',')[0].strip())
                if t_ and int(t_.group(1), 16) in an.instructions:
                    insns[x] = ins
            elif x not in insns and ins[0] == 'move.l' and ins[1].startswith('#$') and not isdata(x, ins[2]):
                if codeptr('move.l', int(ins[1][2:].split(',')[0], 16), ins[1]):   # a callback store
                    insns[x] = ins
    else:
        insns = an.instructions
    if '--funcs-out' in args and executed:        # bodies of the functions that ran (paths a run
        spans = []                                # did not take included): zonepack.py --force
        ran = [f for f in an.functions.values() if any(x in executed for x in (f.get('insn_addrs') or []))]
        # and the functions they call directly (bsr/jsr/bra/jmp to a known function): a path no run took still
        # calls them - left out, their blocks were holes other data filled (SH3 Angel Island 1: entering
        # water, bsr.w \$17412 at \$11F4C ran into data on the disc and crashed)
        starts = {}
        for f in an.functions.values():
            ia = f.get('insn_addrs') or []
            if ia: starts[min(ia)] = f
        CALL = re.compile(r'^\$([0-9a-f]+)(?:\.l|\(pc\))?$', re.I)
        seen = {id(f) for f in ran}; level = ran; callees = []
        for _ in range(1):                         # one level: three made Launch Base too big for its image
            nxt = []
            for f in level:
                for x in f.get('insn_addrs') or []:
                    ins = an.instructions.get(x)
                    if not ins or ins[0].split('.')[0] not in ('bsr', 'jsr', 'bra', 'jmp'):
                        continue
                    m_ = CALL.match(ins[1].strip())
                    g = starts.get(int(m_.group(1), 16)) if m_ else None
                    if g is not None and id(g) not in seen:
                        seen.add(id(g)); nxt.append(g)
            callees = nxt; level = nxt
        for f in ran:
            for x in f.get('insn_addrs') or []:
                if x in an.instructions:
                    spans.append((x, x + an.instructions[x][2]))
        cs = sorted((x, x + an.instructions[x][2]) for f in callees for x in (f.get('insn_addrs') or []) if x in an.instructions)
        # .reach: code reachable from what ran, 4 calls deep - never a hole (zonepack.py --code-file)
        reach = list(callees); lv = list(callees); seen2 = set(seen)
        for _ in range(3):
            nx = []
            for f in lv:
                for x in f.get('insn_addrs') or []:
                    ins = an.instructions.get(x)
                    if not ins or ins[0].split('.')[0] not in ('bsr', 'jsr', 'bra', 'jmp', 'beq', 'bne', 'bcc', 'bcs', 'bpl', 'bmi', 'bge', 'blt', 'bgt', 'ble', 'bhi', 'bls', 'bvc', 'bvs'):
                        continue
                    m_ = CALL.match(ins[1].strip())
                    g = starts.get(int(m_.group(1), 16)) if m_ else None
                    if g is not None and id(g) not in seen2:
                        seen2.add(id(g)); nx.append(g)
            reach += nx; lv = nx
        allc = sorted((x, x + an.instructions[x][2]) for f in reach for x in (f.get('insn_addrs') or []) if x in an.instructions)
        open(args[args.index('--funcs-out') + 1] + '.allcode', 'w').write(''.join(f'{a:06X}-{b:06X}\n' for a, b in allc))
        open(args[args.index('--funcs-out') + 1] + '.callees', 'w').write(''.join(f'{a:06X}-{b:06X}\n' for a, b in cs))
        spans.sort(); merged = []
        for lo_, hi_ in spans:
            if merged and lo_ <= merged[-1][1] + 16:
                merged[-1][1] = max(merged[-1][1], hi_)
            else:
                merged.append([lo_, hi_])
        open(args[args.index('--funcs-out') + 1], 'w').write(''.join(f'{a:06X}-{b:06X}\n' for a, b in merged))
    # --strict-imm: immediates, and operands of instructions that never ran, count as addresses
    # only where the evidence agrees (a 2 MB ROM holds many constants that look like addresses)
    strict = '--strict-imm' in args
    BRANCH = re.compile(r'^(b[a-z]{2,3}|db[a-z]{1,2})(\.[bwsl])?$')
    cross = []                                    # relative references between differently moved ranges
    targets = set()                               # --targets-out: ROM addresses code operands name
    # absolute .l operands of instructions that ran: an address the game used as one - the same operand in an
    # instruction that never ran is that address too (SH1's NewPLC, lea $1D612.l at $15B6, never ran in a zone's
    # captures: AddPLC reads the cue table at $1D612 + 2 x id, never $1D612 itself, so the evidence rule below left it
    # at its cartridge address while AddPLC's identical lea was rewritten; a death or a teleport ran it on the disc:
    # BIOS ROM read as cues, an address error, the game hung - 7 of SH1's teleport runs)
    proven = {int(v, 16) for a, (mn, ops, size, raw) in insns.items() if a in executed for v in ABS_L.findall(ops)}
    for a, (mn, ops, size, raw) in sorted(insns.items()):
        code_bytes.update(range(a, a + size))
        if a in executed:
            ran_bytes.update(range(a, a + size))
        if reloc(a) is not None:
            tgts = [int(v, 16) for v in re.findall(r'\$([0-9a-fA-F]+)\(pc', ops)]
            if BRANCH.match(mn) and mn.split('.')[0] not in ('btst', 'bset', 'bclr', 'bchg'):
                tgts += [int(v, 16) for v in re.findall(r'\$([0-9a-fA-F]+)$', ops)]
            for t in tgts:
                if t < n and (reloc(t) is None or reloc(t) - t != reloc(a) - a):
                    cross.append((a, mn, ops, t))
        m = PCREL.search(ops)
        if m and mn.split('.')[-1] == 'l' and mn.split('.')[0] in ('move', 'movea'):
            t = int(m.group(1), 16)               # a longword table read PC-relative (no read hook
            v0 = int.from_bytes(rom.data[t:t + 4], 'big')   # sees those): its entries while they are
            if not (0x200 <= v0 < n) or v0 & 1:  # ROM addresses; "table - 4" bases (indices from 1)
                t += 4
            while t + 4 <= n:
                v = int.from_bytes(rom.data[t:t + 4], 'big')
                if not (0x200 <= v < n) or v & 1 or data[t:t + 4] != rom.data[t:t + 4]:
                    break
                if reloc(v) is not None:          # an entry this image does not hold (an object
                    data[t:t + 4] = reloc(v).to_bytes(4, 'big'); tables += 1   # another zone uses)
                t += 4                            # stays as it was; the table goes on
        vals = [int(v, 16) for v in ABS_L.findall(ops)]
        if mn.endswith('.l') or mn.split('.')[0] in ('lea', 'pea', 'jsr', 'jmp'):
            imms = [int(v, 16) for v in IMM.findall(ops) if 0x200 <= int(v, 16) < n]
            if mn.split('.')[0] in ('addi', 'subi', 'addq', 'subq', 'andi', 'ori', 'eori', 'add', 'sub', 'and', 'or', 'eor',
                                    'adda', 'suba', 'mulu', 'muls', 'divu', 'divs'):
                imms = []                         # arithmetic: a step, a mask, never an address (SH1's Final
                                                  # Zone boss: addi.l #$20000,$C(a0) moves it down 2 pixels; SH2's
                                                  # suba.l #$A80,a3 turns Normal_palette into Underwater_palette -
                                                  # relocated, the disc's underwater palette stayed empty)
            if executed and strict:               # small round constants are counts/sizes ($800 =
                imms = [v for v in imms if v & 0xFF or v >= 0x10000 or mn.split('.')[0] in ('lea', 'pea', 'movea')]   # 2 KB block)
            if executed and strict and mn == 'move.l' and re.search(r',\s*d[0-7]$', ops):
                # a 16.16 fixed-point number into a data register: $0A0000 = 10.0, SHK's Mushroom Hill vine steps its
                # angle by it ($3E92C; relocated, the vine bent and the player landed 6 pixels high), $10000 = 1.0 at
                # $82244 (an instruction starts there by chance). A round $xx0000 is an address only as a stored
                # callback, an offset table, or where a placed range starts (SHK's art base: move.l #$100000,d6, $12CE6)
                imms = [v for v in imms if v & 0xFFFF or codeptr(mn, v, ops) or offset_table(rom.data, v, n)
                        or any(lo == v for lo, _, _ in regions)]
            if executed and strict:               # an immediate is an address only with evidence:
                rd = lambda x: readdata[x >> 3] >> (x & 7) & 1          # moved into an address
                imms = [v for v in imms if mn.split('.')[0] == 'movea'  # register, an instruction
                        or v in executed or any(rd(x) for x in range(v, min(v + 64, n)))
                        or codeptr(mn, v, ops)
                        or offset_table(rom.data, v, n)]   # starts there, a table of offsets starts there,
                                                  # or data is read there (a sprite table's first entries may never be)
            vals += imms                          # read there (a score of 5000 = $1388 in code is no pointer)
            imm_fixed += len(imms)
        if executed and strict and a not in executed:   # decoded but never run (maybe data
            rd2 = lambda x: readdata[x >> 3] >> (x & 7) & 1         # read as code - a sprite
            vals = [v for v in vals if v >= n or rd2(v) or v in proven     # mapping's frames): its
                    or (mn.split('.')[0] in ('jsr', 'jmp', 'lea', 'pea') and v in an.instructions)   # (code targets count,
                    or codeptr(mn, v, ops)]                                    #  and stored callbacks)
            # (not merely "an instruction starts there": SHK's HUD digits at $E28A decode as code, their $00011F00 is
            # a run's instruction and was rewritten - the lives digit drew 2 rows wrong all along Mushroom Hill 1)
        if '--targets-out' in args:               # operands count only where the evidence agrees
            targets.update(v for v in vals if 0x200 <= v < n)
        for v in vals:
            if v >= n:
                continue                          # RAM, I/O: untouched
            nv = reloc(v)
            if nv is None:
                continue
            b = v.to_bytes(4, 'big')
            for k in range(2, size - 3, 2):       # the extension words holding it
                if data[a + k:a + k + 4] == b:
                    data[a + k:a + k + 4] = nv.to_bytes(4, 'big')
                    fixed += 1
                    break
        for v in (int(x, 16) for x in ABS_W.findall(ops)):
            if 0x200 <= v < min(n, 0x8000):
                short_refs.append((a, mn, ops))
    ptrs = set()
    for f in ptr_files:
        ptrs |= {int(l, 16) for l in open(f) if l.strip()}
    data_fixed = 0
    DECIMAL = {10 ** k for k in range(3, 10)}
    def colours(q):                               # a long of two Mega Drive colours ($0BGR, even nibbles), not 0
        if q < 0 or q + 4 > n: return False
        w1, w2 = int.from_bytes(rom.data[q:q + 2], 'big'), int.from_bytes(rom.data[q + 2:q + 4], 'big')
        return not (w1 | w2) & 0xF111 and (w1 or w2)
    for p in sorted(ptrs):
        if p in code_bytes or data[p:p + 4] != rom.data[p:p + 4]:
            continue                              # an operand (done above) or a table entry
        v = int.from_bytes(rom.data[p:p + 4], 'big')
        if v in DECIMAL or (v < 0x10000 and v % 1000 == 0):
            continue                              # a decimal constant (SHK's powers of ten for its
                                                  #  digit display: 1000 read like a pointer)
        w1, w2 = int.from_bytes(rom.data[p:p + 2], 'big'), int.from_bytes(rom.data[p + 2:p + 4], 'big')
        if colours(p) and (rom.data[p] or (w1 and w2)) and (colours(p - 4) or colours(p + 4)):
            continue                              # a palette, not a tagged pointer: two colours a long, in a row of
                                                  #  them (SHK's title palette $5590, $0800 $0C00 - a "tag" $08 and
                                                  #  $000C00 by the evidence; rewritten, two title colours changed.
                                                  #  SH1, 2 and 3 had 17, 11 and 31 such: palette cycles;
                                                  #  untagged when both colours are set: SHK's Mushroom Hill
                                                  #  cycle $0A9478, $000A $0020 - an address $0A0020 rewritten,
                                                  #  two colours wrong all through the act; SH1 18, SH2 14)
        if 0x200 <= (v & 0xFFFFFF) < n and reloc(v & 0xFFFFFF) is not None:   # a top-byte tag stays
            data[p:p + 4] = ((v & 0xFF000000) | reloc(v & 0xFFFFFF)).to_bytes(4, 'big')
            data_fixed += 1
    scanned = 0
    if '--scan-tables' in args:                   # longwords in data naming an offset table
        skip = ran_bytes if executed else code_bytes   # with evidence: data inside code areas too
        # not a table's address either: a long inside 1 KB or more read without a gap (packed art, a stream: SH3K' title at $34F6A0 - $3509D6 rewritten, the picture was garbage from there on; a pointer table so read is
        # in the evidence's pointers) or in a --keep range (art)
        stream, a_ = bytearray(n), 0
        while a_ < n:
            if not (readdata[a_ >> 3] >> (a_ & 7) & 1): a_ += 1; continue
            e_ = a_
            while e_ < n and readdata[e_ >> 3] >> (e_ & 7) & 1: e_ += 1
            if e_ - a_ >= 0x400: stream[a_:e_] = b'\1' * (e_ - a_)
            a_ = e_
        for lo, hi in keep: stream[lo:hi] = b'\1' * (hi - lo)
        for lo, hi, _ in regions:                 # (an object's attribute block: mappings, art)
            for p in range(lo + (lo & 1), hi - 3, 2):
                if p in skip or data[p:p + 4] != rom.data[p:p + 4]:
                    continue
                if stream[p] and stream[p + 3] and p not in ptrs:
                    continue
                v = int.from_bytes(rom.data[p:p + 4], 'big')
                # a long the runs read whose target they never read is data, not a table's address: SHK's Knuckles
                # move tables ($19D28: 0003 0018) name an offset table by chance; rewritten, Knuckles ended a pixel
                # off the cartridge's path. (Read alone is not enough: an object's mappings pointer is read too, and
                # its table then is - skipping those garbled SHK's intro and hung it.)
                rd = lambda x: readdata[x >> 3] >> (x & 7) & 1
                if p not in ptrs and any(rd(x) for x in range(p, p + 4)) and v < n and not any(rd(x) for x in range(v, min(n, v + 16))):
                    continue
                if v < n and reloc(v) is not None and offset_table(rom.data, v, n):
                    data[p:p + 4] = reloc(v).to_bytes(4, 'big'); scanned += 1
    for i in range(1, 64):                        # vectors (not the initial SSP)
        v = int.from_bytes(rom.data[i * 4:i * 4 + 4], 'big')
        if 0x200 <= v < n and reloc(v) is not None:
            data[i * 4:i * 4 + 4] = reloc(v).to_bytes(4, 'big')
    for h in (0x1A0, 0x1A4):                      # header ROM start/end: games' checksum loops use them
        v = int.from_bytes(rom.data[h:h + 4], 'big')
        if v < n and reloc(v) is not None:
            data[h:h + 4] = reloc(v).to_bytes(4, 'big')
    for ad, hx in patches:
        data[ad:ad + len(hx)] = hx
    s = sum(int.from_bytes(data[i:i + 2], 'big') for i in range(0x200, n - 1, 2)) & 0xFFFF
    data[0x18E:0x190] = s.to_bytes(2, 'big')      # checksum of the relocated image
    open(out + '.bin', 'wb').write(data)

    cart = bytearray(b'\x4a\xfc' * (0x400000 // 2))        # ILLEGAL everywhere
    cart[0:0x200] = data[0:0x200]                          # relocated vectors + header
    for lo, hi, new in regions:                            # each region where it now lives
        cart[new:new + (hi - lo)] = data[lo:hi]
    for ad, b in blobs:
        cart[ad:ad + len(b)] = b
    open(out + '.trapcart.md', 'wb').write(cart)
    open(out + '.map', 'w').write(''.join(f'{lo:06X}-{hi:06X}={new:06X}\n' for lo, hi, new in regions))
    # PC-relative references whose source and target are both in the image but moved apart: the displacement
    # is rewritten where the new distance still fits (SH3 Angel Island 1: bsr.w \$115FE at \$18F5E, a hurt path
    # no recording took, its function placed apart from the routine - the disc called into data and crashed)
    redisp = 0
    fcode = {x for f in an.functions.values() for x in (f.get('insn_addrs') or [])}   # real code only: data the
    for a, mn, ops, t in cross:                   # decoder took for an instruction stays as it is (a table entry at
        if reloc(t) is None or reloc(a) is None or (a not in fcode and a not in executed):   # \$C03C had been "re-aimed")
            continue
        w = int.from_bytes(rom.data[a:a + 2], 'big')
        d = reloc(t) - (reloc(a) + 2)
        if (w & 0xF000) == 0x6000 and (w & 0xFF) == 0:              # bra/bsr/bcc.w: 16-bit at +2
            ok = -0x8000 <= d < 0x8000
            if ok: data[a + 2:a + 4] = (d & 0xFFFF).to_bytes(2, 'big')
        elif (w & 0xF000) == 0x6000:                                 # .s: 8-bit in the opcode
            ok = -0x80 <= d < 0x80 and d not in (0, -1)
            if ok: data[a + 1] = d & 0xFF
        elif (w & 0xF0F8) == 0x50C8 or w in (0x4EBA, 0x4EFA, 0x487A) or (w & 0xF1FF) == 0x41FA:   # dbcc, jsr/jmp/pea/lea d16(pc)
            ok = -0x8000 <= d < 0x8000
            if ok: data[a + 2:a + 4] = (d & 0xFFFF).to_bytes(2, 'big')
        else:
            ok = False
        redisp += ok
    print(f'{redisp} PC-relative references re-aimed (both ends here, moved apart)')
    print(f'{len(executed) or len(an.instructions)} instructions considered, {tables} PC-relative table entries; {fixed} absolute ROM references rewritten '
          f'({imm_fixed} of them immediates); {data_fixed} data pointers (of {len(ptrs)} seen); '
          f'{len(short_refs)} .w ROM references (not rewritable); {scanned} table pointers found in data:')
    for a, mn, ops in short_refs[:20]:
        print(f'  ${a:06X}  {mn} {ops}')
    if '--targets-out' in args:                   # for zonepack.py --near: tables start there
        open(args[args.index('--targets-out') + 1], 'w').write(''.join(f'{t:06X}\n' for t in sorted(targets)))
    if '--cross-out' in args:                     # for zonepack.py --join: source target per line
        open(args[args.index('--cross-out') + 1], 'w').write(''.join(f'{a:06X} {t:06X}\n' for a, _, _, t in cross))
    if cross:                                     # --map cut points must not split these
        print(f'{len(cross)} PC-relative references cross a --map boundary (target moved differently):')
        for a, mn, ops, t in cross[:40]:
            print(f'  ${a:06X}  {mn} {ops}  -> ${t:06X}' + ('' if reloc(t) is not None else ' (unmapped)'))
    print(f'{out}.bin ({n} bytes, for ${off:X}), {out}.trapcart.md (test: PS_TRAP=200-{off:X})')


if __name__ == '__main__':
    main()
