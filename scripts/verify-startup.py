#!/usr/bin/env python3
"""Check linked Book E startup against a cold-SRAM ECC model.

Runs actual ELF instructions up to the first stack store. This models startup
instructions and SRAM access widths, not MCU caches, buses or peripherals.
Usage: python3 scripts/verify-startup.py build/<preset>/firmware.elf
"""
import struct
import sys
from pathlib import Path


def signed(value, bits):
    return value - (1 << bits) if value & (1 << (bits - 1)) else value


class Startup:
    def __init__(self, path):
        elf = Path(path).read_bytes()
        assert elf[:6] == b'\x7fELF\x01\x02', 'Expected ELF32 big endian'
        header = struct.unpack_from('>16sHHIIIIIHHHHHH', elf)
        sections = [struct.unpack_from('>10I', elf, header[6] + i * header[11])
                    for i in range(header[12])]
        self.symbols = {}
        for section in sections:
            if section[1] != 2:  # SHT_SYMTAB
                continue
            strings = sections[section[6]]
            names = elf[strings[4]:strings[4] + strings[5]]
            for offset in range(section[4], section[4] + section[5], section[9]):
                name, value, _, _, _, _ = struct.unpack_from('>IIIBBH', elf, offset)
                name = names[name:names.find(b'\0', name)].decode()
                self.symbols[name] = value
        self.mem = bytearray(b'\xa5' * 0x40000)
        self.valid = set()
        start, end = self.symbols['_start'], self.symbols['__IMAGE_END']
        for section in sections:
            _, kind, flags, address, offset, size, *_ = section
            if kind != 8 and flags & 2 and start <= address < end:
                self.mem[address - 0x40000000:address - 0x40000000 + size] = elf[offset:offset + size]
        # Check the actual upload artifact, including linker alignment padding.
        binaries = list(Path(path).parent.glob('Kernel-E*.bin'))
        assert len(binaries) == 1, 'Expected one kernel upload binary beside the ELF'
        image = binaries[0].read_bytes()
        assert len(image) == end - start, 'Upload image does not cover initialized data exactly'
        self.mem[start - 0x40000000:end - 0x40000000] = image
        self.valid.update(range(start, end, 8))
        assert start % 8 == end % 8 == 0
        self.original = bytes(self.mem)
        self.r = [0xDEADBEEF] * 32
        self.lr = 0
        self.cr = [False] * 32
        self.pc = start
        self.services = []
        self.swt_keys = []
        self.swt_mcr = 0xFF00010B
        self.count = 0
        self.writes = []

    def write(self, address, data, ecc=False):
        if address == 0xFFF38010:
            self.swt_keys.append(int.from_bytes(data, 'big'))
            return
        if address == 0xFFF38000:
            self.swt_mcr = int.from_bytes(data, 'big')
            return
        assert 0x40000000 <= address < 0x40040000, hex(address)
        if ecc:
            assert address % 8 == 0 and len(data) % 8 == 0
            self.valid.update(range(address, address + len(data), 8))
        else:
            assert address & ~7 in self.valid, f'Write before ECC initialization: {address:#x}'
        self.writes.append((address, len(data)))
        i = address - 0x40000000
        self.mem[i:i + len(data)] = data

    def branch(self, word):
        bo, bi = word >> 21 & 31, word >> 16 & 31
        assert bo in (4, 12, 20), f'Unsupported branch option {bo}'
        return bo == 20 or self.cr[bi] == (bo == 12)

    def step(self):
        self.count += 1
        assert self.count < 200000, 'Startup did not terminate'
        word = struct.unpack_from('>I', self.mem, self.pc - 0x40000000)[0]
        op, rt, ra, rb = word >> 26, word >> 21 & 31, word >> 16 & 31, word >> 11 & 31
        imm, xo = word & 0xFFFF, word >> 1 & 1023
        next_pc = self.pc + 4
        if op in (14, 15):  # addi/addis (li/lis)
            self.r[rt] = ((self.r[ra] if ra else 0) + (signed(imm, 16) << (16 if op == 15 else 0))) & 0xFFFFFFFF
        elif op in (24, 25, 26):  # ori/oris/xori
            self.r[ra] = (self.r[rt] ^ imm) if op == 26 else self.r[rt] | (imm << (16 if op == 25 else 0))
        elif op == 21:  # rlwinm
            shift, begin, end = rb, word >> 6 & 31, word >> 1 & 31
            mask = sum(1 << (31 - n) for n in range(32) if (begin <= n <= end if begin <= end else n >= begin or n <= end))
            value = self.r[rt]
            self.r[ra] = ((value << shift | value >> (32 - shift)) & mask) & 0xFFFFFFFF
        elif op == 31:
            if xo == 32:  # cmplw
                self.cr[:3] = [self.r[ra] < self.r[rb], self.r[ra] > self.r[rb], self.r[ra] == self.r[rb]]
            elif xo == 467:  # mtspr
                spr = ra | rb << 5
                if spr == 8:
                    self.lr = self.r[rt]
                elif spr == 336:
                    assert self.r[rt] == 0xC0000000, 'Must acknowledge ENW and WIS'
                    self.services.append(self.count)
            elif xo == 83:  # mfmsr
                self.r[rt] = 0
            else:
                assert xo in (146, 163, 144, 598), f'Unsupported XO {xo} at {self.pc:#x}'
        elif op == 19:
            if xo == 16 and self.branch(word):  # bclr/blr
                next_pc = self.lr
            else:
                assert xo in (16, 150), f'Unsupported opcode 19/{xo}'
        elif op == 18:  # b/bl
            next_pc = self.pc + signed(word & 0x03FFFFFC, 26)
            if word & 1:
                self.lr = self.pc + 4
        elif op == 16:  # bc
            if self.branch(word):
                next_pc = self.pc + signed(word & 0xFFFC, 16)
        elif op == 47:  # stmw: aligned even register pairs produce 64-bit writes
            address = self.r[ra] + signed(imm, 16)
            self.write(address, b''.join(v.to_bytes(4, 'big') for v in self.r[rt:]), ecc=True)
        elif op == 32:  # lwz (only SWT MMIO before stack)
            assert self.r[ra] + signed(imm, 16) == 0xFFF38000
            self.r[rt] = self.swt_mcr
        elif op in (36, 37):  # stw/stwu
            address = (self.r[ra] + signed(imm, 16)) & 0xFFFFFFFF
            self.write(address, self.r[rt].to_bytes(4, 'big'))
            if op == 37:
                assert ra == 1, 'Expected first stack frame'
                self.r[ra] = address
                return False
        else:
            raise AssertionError(f'Unsupported opcode {op} at {self.pc:#x}')
        self.pc = next_pc
        return True

    def check(self):
        while self.step():
            pass
        assert self.services[0] <= 4, 'Watchdog must be serviced at entry'
        assert max(b - a for a, b in zip(self.services, self.services[1:])) < 100
        s = self.symbols
        runtime = (s['__ECC_RAM_START'], s['__ECC_RAM_END'])
        bss = (s['__BSS_START'], s['__BSS_END'])
        heap = (s['__ECC_HEAP_START'], s['__ECC_HEAP_END'])
        ranges = (runtime, bss, heap)
        for start, end in ranges:
            if start == end:
                continue
            assert start % 8 == end % 8 == 0
            assert all(address in self.valid for address in range(start, end, 8))
            assert not any(self.mem[start - 0x40000000:end - 0x40000000]), 'Runtime RAM must be zero'
        start, end = s['_start'], s['__IMAGE_END']
        assert self.mem[start - 0x40000000:end - 0x40000000] == self.original[start - 0x40000000:end - 0x40000000], 'Downloaded code/data changed'
        for address, size in self.writes:
            assert any(lo <= address and address + size <= hi for lo, hi in ranges), 'Write outside kernel-owned RAM'
        assert self.r[1] == s['__SP_INIT'] - 64
        if self.swt_keys:
            assert self.swt_keys == [0xC520, 0xD928], 'Wrong SWT unlock halfword'
            assert self.swt_mcr == 0xFF00010A, 'SWT configuration changed beyond WEN'
        print(f'{Path(sys.argv[1]).name}: cold RAM, image preservation, first stack access and {len(self.services)} watchdog services verified')


if __name__ == '__main__':
    Startup(sys.argv[1]).check()
    # Invoke the linked helper on an empty range: no writes and no underflow.
    empty = Startup(sys.argv[1])
    empty.pc = empty.symbols['InitializeECCRange']
    empty.r[5] = empty.r[6] = empty.symbols['__ECC_RAM_START']
    empty.lr = 0
    while empty.pc:
        assert empty.step()
    assert not empty.writes and empty.services
    print('Empty ECC range verified')
