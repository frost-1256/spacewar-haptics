# SPDX-License-Identifier: MIT
"""Fails if an ARM64 disassembly (dumpbin /disasm:nobytes) contains floating-point arithmetic.

SIMD loads, stores and moves of the compiler's memory copies are counted, not refused:
the ARM64 Windows kernel saves these registers. FMOV between registers is such a move.
String constants (??_C@ labels), which the KMDF stub keeps in a code section, are skipped.
"""
import re
import sys

LINE = re.compile(r"^\s+[0-9A-F]{16}:\s+([a-z][a-z0-9.]*)\b(.*)$")  # mnemonics are lower case, data is not
ARITHMETIC = re.compile(r"^(f[a-z]{2}|scvtf|ucvtf|bf(cvt|dot|mla|mmla))", re.I)


def main() -> int:
    total = simd = 0
    in_string = False
    bad = []
    with open(sys.argv[1], encoding="utf-8", errors="replace") as listing:
        for line in listing:
            if line[:1].strip():
                in_string = line.startswith("??_C@")
            match = None if in_string else LINE.match(line)
            if not match:
                continue
            total += 1
            if re.search(r"\b[vqdsh]\d{1,2}\b", match.group(2)):
                simd += 1
            name = match.group(1).lower()
            if ARITHMETIC.match(name) and name != "fmov":
                bad.append(line.strip())
    if total < 500:
        print(f"FP check: only {total} instructions found, listing not understood")
        return 1
    print(f"FP check: {total} instructions, {len(bad)} floating-point, {simd} with SIMD registers")
    print("\n".join(bad[:20]))
    return 1 if bad else 0


sys.exit(main())
