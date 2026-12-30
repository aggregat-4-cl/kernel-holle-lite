#!/usr/bin/env python3
"""Seed deterministic nonzero i8 and ternary weight rows in K2 .hisa.

Signature: Aggregat 4 - Chile
License: Apache-2.0

Othila 64 static initializers are defined only for Tensor<i4>. For the
i8 (VDOT_I8) and t2 (ternary) cognitive autotests, this build helper writes
deterministic raw 32-byte .i4row payloads into the weight section emitted
by hipatia-64 before hipatia-asm assembles the final .himg.
"""
import argparse
from pathlib import Path
import sys

ROW_BYTES = 32
TOTAL_ROWS = 448

# Weight-section layout (byte offsets relative to 0x00010000):
#   W8 0x0000..0x0FFF (128 rows)
#   X8 0x1000..0x1FFF (128 rows)
#   W4 0x2000..0x27FF ( 64 rows, native Othila fill(1))
#   X4 0x2800..0x2FFF ( 64 rows, native Othila fill(1))
#   W2 0x3000..0x33FF ( 32 rows)
#   X2 0x3400..0x37FF ( 32 rows)
W8_START, W8_END = 0, 128
X8_START, X8_END = 128, 256
W2_START, W2_END = 384, 416
X2_START, X2_END = 416, 448


def i8_row(index, is_weight):
    if is_weight:
        base = (index * 5 + 3) % 17
        vals = [((base + k * 5) % 17) - 8 for k in range(ROW_BYTES)]
    else:
        base = (index * 3 + 1) % 9
        vals = [((base + k * 3) % 9) - 4 for k in range(ROW_BYTES)]
    return bytes(v & 0xFF for v in vals)


def t2_row(index, is_weight):
    out = bytearray(ROW_BYTES)
    for byte_i in range(ROW_BYTES):
        code_byte = 0
        for k in range(4):
            e = byte_i * 4 + k
            if is_weight:
                code = (0, 1, 3)[(index * 3 + e * 5) % 3]
            else:
                code = (1, 3, 0)[(index * 2 + e * 7) % 3]
            code_byte |= code << (2 * k)
        out[byte_i] = code_byte
    return bytes(out)


def expected_rows():
    rows = [bytearray(ROW_BYTES) for _ in range(TOTAL_ROWS)]
    for r in range(W8_START, W8_END):
        rows[r][:] = i8_row(r - W8_START, True)
    for r in range(X8_START, X8_END):
        rows[r][:] = i8_row(r - X8_START, False)
    # W4 and X4 rows are left exactly as emitted by hipatia-64 (0x11 fill).
    for r in range(W2_START, W2_END):
        rows[r][:] = t2_row(r - W2_START, True)
    for r in range(X2_START, X2_END):
        rows[r][:] = t2_row(r - X2_START, False)
    return rows


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("input_hisa")
    ap.add_argument("output_hisa")
    args = ap.parse_args()

    src = Path(args.input_hisa)
    lines = src.read_text().splitlines(keepends=True)
    row_idx = [i for i, line in enumerate(lines) if line.startswith(".i4row 0x")]
    if len(row_idx) != TOTAL_ROWS:
        print(f"seed_k2: expected {TOTAL_ROWS} .i4row lines, found {len(row_idx)}",
              file=sys.stderr)
        return 1

    rows = expected_rows()
    for n, line_no in enumerate(row_idx):
        ending = "\n" if lines[line_no].endswith("\n") else ""
        if W8_START <= n < X8_END or W2_START <= n < X2_END:
            lines[line_no] = ".i4row 0x" + bytes(rows[n]).hex() + ending

    Path(args.output_hisa).write_text("".join(lines))
    print(f"seed_k2: patched {X8_END - W8_START} i8 rows and "
          f"{X2_END - W2_START} ternary rows in {args.output_hisa}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
