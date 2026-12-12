#!/usr/bin/env python3
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exact RGB888 viewport oracle shared by live research and regression checks."""


def viewport(drawable, width, height, left, top, view_width, view_height):
    if len(drawable) != width * height * 3 or not (0 <= left <= width - view_width and
                                                  0 <= top <= height - view_height):
        raise ValueError('invalid RGB888 drawable or viewport')
    if view_width <= 0 or view_height <= 0:
        raise ValueError('empty viewport')
    return b''.join(drawable[((y + top) * width + left) * 3:
                             ((y + top) * width + left + view_width) * 3]
                    for y in range(view_height))


def difference(expected, actual, width):
    if width <= 0 or len(expected) != len(actual) or len(expected) % (width * 3):
        raise ValueError('RGB888 dimensions differ')
    if expected == actual:
        return None
    offsets = [i for i in range(0, len(expected), 3) if expected[i:i + 3] != actual[i:i + 3]]
    first = offsets[0]
    return {'pixels': len(offsets), 'first': [first // 3 % width, first // 3 // width],
            'expected_rgb': list(expected[first:first + 3]), 'actual_rgb': list(actual[first:first + 3])}


if __name__ == '__main__':
    import unittest

    class OracleChecks(unittest.TestCase):
        def test_native_viewport_ignores_only_border(self):
            self.assertEqual(viewport(bytes(range(36)), 4, 3, 1, 1, 2, 1), bytes(range(15, 21)))

        def test_exact_rgb_equality(self):
            self.assertIsNone(difference(b'\x00\x80\xff' * 4, b'\x00\x80\xff' * 4, 2))

        def test_one_pixel_mismatch_location_and_color(self):
            actual = bytearray(18)
            actual[14] = 1
            self.assertEqual(difference(bytes(18), actual, 3),
                             {'pixels': 1, 'first': [1, 1], 'expected_rgb': [0, 0, 0], 'actual_rgb': [0, 0, 1]})

        def test_known_patch_detected(self):
            result = difference(bytes(36), b'\x12\x34\x56' * 12, 4)
            self.assertEqual(result['pixels'], 12)
            self.assertEqual(result['first'], [0, 0])

        def test_invalid_viewport_rejected(self):
            with self.assertRaises(ValueError):
                viewport(bytes(36), 4, 3, 3, 0, 2, 1)

    unittest.main()
