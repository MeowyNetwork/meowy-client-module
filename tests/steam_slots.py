"""Names the slots of a Steamworks interface's call table from steam_api64.dll's flat exports.

Each flat export SteamAPI_<Interface>_<Method>(self, ...) loads the object's table and jumps
(or calls) through one entry: the entry's offset / 8 is the slot. For steam_trace's report.

usage: python tests/steam_slots.py <path to steam_api64.dll> [ISteamUGC]
"""
import sys

import pefile
from capstone import CS_ARCH_X86, CS_MODE_64, Cs
from capstone.x86 import X86_OP_MEM


def slots(path, interface):
    pe = pefile.PE(path, fast_load=True)
    pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXPORT']])
    md = Cs(CS_ARCH_X86, CS_MODE_64)
    md.detail = True
    prefix = f'SteamAPI_{interface}_'
    found = {}
    for e in pe.DIRECTORY_ENTRY_EXPORT.symbols:
        if not e.name or not e.name.decode().startswith(prefix):
            continue
        code = pe.get_data(e.address, 96)
        for ins in md.disasm(code, e.address):
            if ins.mnemonic in ('jmp', 'call') and ins.operands and ins.operands[0].type == X86_OP_MEM:
                mem = ins.operands[0].mem
                if mem.base != 0 and mem.index == 0 and mem.disp % 8 == 0 and mem.disp < 8 * 200:
                    found[mem.disp // 8] = e.name.decode()[len(prefix):]
                    break
            if ins.mnemonic == 'ret':
                break
    return found


if __name__ == '__main__':
    table = slots(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else 'ISteamUGC')
    for slot in sorted(table):
        print(f'{slot:3d}  {table[slot]}')
