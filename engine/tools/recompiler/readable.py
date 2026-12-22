"""readable.py: names in the generated C, at no cost - each name is a macro whose body is the exact text it
replaces, so the compiler sees the same tokens and the native executable is the same bytes.

  level 1  registers: g_m68k.d[N] -> DN, g_m68k.a[N] -> AN
           hardware:  the Mega Drive's own port names (VDP_DATA, VDP_CTRL, Z80_BUSREQ, IO_DATA1, ...) where a
                      bus access or an address register load names that port
  level 2  RAM:       a work-RAM address a bus access or an address register load names -> RAM_XXXX, or our own
                      name for it from games/T/names.json {"ram": {"F604": "JOYPAD_HELD", ...}} (names we chose;
                      the community disassemblies stay maps, never a source of names)

apply() is generate.py's last pass on every line of a function, and c2bin.py applies it to the translator's
output, so c2bin still proves that the readable C is the cartridge. header() is recomp_names.h (the macros).
"""
import json
import os
import re

HW = {   # Mega Drive hardware (Sega's documentation), by the literal the translator writes
    '0xC00000': 'VDP_DATA', '0xC00002': 'VDP_DATA2', '0xC00004': 'VDP_CTRL', '0xC00006': 'VDP_CTRL2',
    '0xC00008': 'VDP_HVCOUNT', '0xC00011': 'PSG_PORT',
    '0xA10001': 'IO_VERSION', '0xA10003': 'IO_DATA1', '0xA10005': 'IO_DATA2', '0xA10007': 'IO_DATA_EXP',
    '0xA10009': 'IO_CTRL1', '0xA1000B': 'IO_CTRL2', '0xA1000D': 'IO_CTRL_EXP',
    '0xA10008': 'IO_CTRL1_W', '0xA1000C': 'IO_CTRL_EXP_W',
    '0xA11100': 'Z80_BUSREQ', '0xA11200': 'Z80_RESET', '0xA14000': 'TMSS_SEGA', '0xA130F1': 'SRAM_CTRL',
    '0xA04000': 'YM_ADDR0', '0xA04001': 'YM_DATA0', '0xA04002': 'YM_ADDR1', '0xA04003': 'YM_DATA1',
}
REG = re.compile(r'g_m68k\.([da])\[([0-7])\]')
# an address operand: a bus access's first argument, or the value an address register is loaded with
ADDR = re.compile(r'(\bbus_(?:read|write)(?:8|16|32)\(|\bA[0-7] = )(0x[0-9A-Fa-f]+)\b(?=[,);])')


class Names:
    def __init__(self, game_dir=None):
        own = {}
        p = game_dir and os.path.join(game_dir, 'names.json')
        if p and os.path.exists(p):
            own = {k.upper(): v for k, v in json.load(open(p)).get('ram', {}).items()}
        taken = set(HW.values()) | {f'{r}{i}' for r in 'DA' for i in range(8)}
        bad = [v for v in own.values() if not re.fullmatch(r'[A-Z][A-Z0-9_]*', v) or v.startswith('RAM_') or v in taken]
        dup = {v for v in own.values() if list(own.values()).count(v) > 1}
        if bad or dup:      # upper case (macros: no C identifier is caught), ours, one address each: a name stands for one literal
            raise SystemExit(f'{p}: names not upper-case macro names of ours {bad}, or for several addresses {sorted(dup)}')
        self.own = own
        self.used = {}        # macro name -> the literal it stands for

    def _name(self, lit):
        """the name of an address literal, or None; a name always stands for one exact literal"""
        n = HW.get(lit)
        if n is None:
            v = int(lit, 16)
            if len(lit) == 10 and v >> 16 == 0xFFFF:      # $FFFFxxxx: work RAM, as the 68000 sign-extends it
                n = self.own.get(f'{v & 0xFFFF:04X}') or f'RAM_{v & 0xFFFF:04X}'
            elif len(lit) == 8 and v >> 16 == 0xFF:       # $FFxxxx: the same RAM, a 24-bit literal (other value)
                n = (self.own.get(f'{v & 0xFFFF:04X}') or f'RAM_{v & 0xFFFF:04X}') + '_24'
        if n is None or self.used.get(n, lit) != lit:
            return None
        return n

    def apply(self, line):
        line = REG.sub(lambda m: m.group(1).upper() + m.group(2), line)

        def addr(m):
            n = self._name(m.group(2))
            if not n:
                return m.group(0)
            self.used[n] = m.group(2)
            return m.group(1) + n
        return ADDR.sub(addr, line)

    def header(self):
        out = ['/* Auto-generated: the names in the generated C (readable.py). Each is the exact text it',
               ' * replaced, so the compiled code is the same. */',
               '#ifndef RECOMP_NAMES_H', '#define RECOMP_NAMES_H', '']
        out += [f'#define D{i} g_m68k.d[{i}]' for i in range(8)]
        out += [f'#define A{i} g_m68k.a[{i}]' for i in range(8)]
        out.append('')
        out += [f'#define {n} {lit}' for n, lit in sorted(self.used.items())]
        out += ['', '#endif /* RECOMP_NAMES_H */', '']
        return '\n'.join(out)
