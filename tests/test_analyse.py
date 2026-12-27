# SPDX-License-Identifier: MIT
# Copyright (c) 2026 sanyokkua and contributors
"""tools/recomp/analyse.py: how many entries a jump table has. The program is made up."""
import os
import struct
import sys
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.realpath(__file__)), "..", "tools", "recomp"))
import analyse  # noqa: E402

BASE, CODE, TABLE = 0x82000000, 0x82001000, 0x82000100
LIS, ADDI, LBZX, ADD, MTCTR, BCTR, NOP = 0x3C000000, 0x38000000, 0x7C0000AE, 0x7C000214, 0x7C0903A6, 0x4E800420, 0x60000000


def d(op, reg, ra, low):
    return op | reg << 21 | ra << 16 | (low & 0xFFFF)


def image(before, index, after=()):
    """`before`, then a jump through a table of bytes at TABLE, read with register `index`; its 80 bytes lead to 60 instructions.
    `after`: instructions between the read and the jump."""
    code = before + [d(LIS, 12, 0, 0x8200), d(ADDI, 12, 12, TABLE & 0xFFFF), LBZX | 12 << 16 | index << 11]
    first = CODE + 4 * (len(code) + len(after) + 5)
    code += [d(LIS, 12, 0, 0x8200), *after, d(ADDI, 12, 12, first & 0xFFFF), ADD | 12 << 21 | 12 << 16, MTCTR | 12 << 21, BCTR]
    jump = CODE + 4 * (len(code) - 1)
    code += [NOP] * 80
    im = analyse.Image.__new__(analyse.Image)
    im.base, im.data = BASE, bytearray(0x2000)
    im.end, im.code = BASE + len(im.data), [(CODE, CODE + 4 * len(code))]
    for i in range(80):
        im.data[TABLE - BASE + i] = 4 * (i % 60)
    struct.pack_into(">%dI" % len(code), im.data, CODE - BASE, *code)
    return im, jump


CMPLWI_R3_0, CMPLWI_R10_9, BEQ, BGT = 0x28030000, 0x280A0009, 0x41820100, 0x41810100
MASK_R10 = 0x550A06BE                     # clrlwi r10,r8,26: 0 to 63


class Tables(unittest.TestCase):
    def entries(self, before, index, after=()):
        im, jump = image(before, index, after)
        return analyse.read_table(im, jump, CODE)

    def test_the_compare_of_the_index_is_the_bound(self):
        targets, bound = self.entries([CMPLWI_R10_9, BGT], 10)
        self.assertEqual((len(targets), bound), (10, True))

    def test_a_compare_of_another_register_is_not(self):
        targets, bound = self.entries([CMPLWI_R3_0, BEQ, MASK_R10], 10)
        self.assertEqual((len(targets), bound), (64, True))

    def test_the_index_compared_further_up(self):
        skip = 0x48000008                       # b +8: the other compare stands behind a jump
        targets, bound = self.entries([CMPLWI_R10_9, BGT, skip, CMPLWI_R3_0, BEQ], 10)
        self.assertEqual((len(targets), bound), (10, True))

    def test_the_index_compared_before_it_was_made(self):
        load = 0x81430000                       # lwz r10,0(r3): another value than the compared one, so nothing is known
        targets, bound = self.entries([CMPLWI_R10_9, BGT, load, CMPLWI_R3_0, BEQ], 10)
        self.assertFalse(bound)

    def test_a_compare_before_the_index_is_copied_or_shifted(self):
        for move in (0x7D455378, 0x5545103A):       # mr r5,r10; slwi r5,r10,2
            targets, bound = self.entries([CMPLWI_R10_9, BGT, move], 5)
            self.assertEqual((len(targets), bound), (10, True))

    def test_a_nop_between_the_read_and_the_jump(self):          # nop is "ori r0,r0,0", and r0 holds what was read
        self.assertEqual(len(self.entries([CMPLWI_R10_9, BGT], 10, [NOP])[0]), 10)


if __name__ == "__main__":
    unittest.main()
