#!/usr/bin/env python3
"""Validate the GHASH carryless-multiply representation before x86 lowering.

The input and output use the bit order of GCM. Integer vectors model x86 XMM
registers with their least-significant lane in the low bits. This checks the
H twist, three-product Karatsuba assembly and two-stage reduction separately
from code emission or CPU feature detection.
"""
import random

MASK64 = (1 << 64) - 1
MASK128 = (1 << 128) - 1


def multiply64(a, b):
    result = 0
    for bit in range(64):
        if (b >> bit) & 1:
            result ^= a << bit
    return result


def shift_lanes_left(x, count):
    return ((((x >> 64) << count) & MASK64) << 64) | (((x & MASK64) << count) & MASK64)


def shift_lanes_right(x, count):
    return (((x >> 64) >> count) << 64) | ((x & MASK64) >> count)


def ghash_reference(x, h):
    result = 0
    for bit in range(128):
        if (x >> (127 - bit)) & 1:
            result ^= h
        h = (h >> 1) ^ ((0xE1 << 120) if h & 1 else 0)
    return result


def ghash_clmul_model(x, h):
    # OpenSSL's key setup multiplies the reflected H by x. x and h are
    # network-order integer values, already equivalent to the shuffled XMMs.
    carry = h >> 127
    twisted = (h << 1) & MASK128
    if carry:
        twisted ^= (0xC2 << 120) | 1
    xlo, xhi = x & MASK64, x >> 64
    hlo, hhi = twisted & MASK64, twisted >> 64
    low = multiply64(xlo, hlo)
    high = multiply64(xhi, hhi)
    middle = multiply64(xlo ^ xhi, hlo ^ hhi) ^ low ^ high
    lo = low ^ ((middle << 64) & MASK128)
    hi = high ^ (middle >> 64)

    # Each qword shift is lane-local. Byte shifts move between the lanes.
    t2 = lo
    t1 = lo
    lo = shift_lanes_left(lo, 5)
    t1 ^= lo
    lo = shift_lanes_left(lo, 1) ^ t1
    lo = shift_lanes_left(lo, 57)
    t1 = lo >> 64
    lo = ((lo << 64) & MASK128) ^ t2
    hi ^= t1
    t2 = lo
    lo = shift_lanes_right(lo, 1)
    hi ^= t2
    t2 ^= lo
    lo = shift_lanes_right(lo, 5) ^ t2
    return shift_lanes_right(lo, 1) ^ hi


def main():
    rng = random.Random(0x4748415348)
    # All pairs of polynomial basis elements exercise every product bit,
    # including reduction and both halves of the Karatsuba cross term.
    cases = [(1 << a, 1 << b) for a in range(128) for b in range(128)]
    cases.extend((rng.getrandbits(128), rng.getrandbits(128)) for _ in range(4096))
    cases.extend([(0, 0), (MASK128, MASK128), (1 << 127, MASK128)])
    for x, h in cases:
        actual = ghash_clmul_model(x, h)
        expected = ghash_reference(x, h)
        if actual != expected:
            raise AssertionError(f'x={x:032x} h={h:032x} got={actual:032x} expected={expected:032x}')
    for _ in range(128):
        h = rng.getrandbits(128)
        actual = expected = 0
        for _ in range(16):
            block = rng.getrandbits(128)
            actual = ghash_clmul_model(actual ^ block, h)
            expected = ghash_reference(expected ^ block, h)
            if actual != expected:
                raise AssertionError('multi-block GHASH mismatch')
    print(f'GHASH carryless model: {len(cases)} cases match the bit-serial reference')


if __name__ == '__main__':
    main()
