#!/usr/bin/env python3
"""
Converts one of the game's ARM sound data files (sound/*.s) into a file the x86 GNU assembler
accepts, with every .include inlined.

    sound_asm.py <input.s> <output.s> [--underscore] [--root <folder>]

ARM gas and x86 gas differ in a few directives used by the song data:
  - '@' starts a comment on ARM, it is not a comment character on x86
  - .word is 32 bits on ARM, 16 bits on x86 (-> .long)
  - .align N means 2^N bytes on ARM, N bytes on x86 (-> .p2align N)
With --underscore (Windows), every global symbol also gets a '_'-prefixed alias, the name C
code links against on win32. With --root, .incbin files are taken from that folder when it has
them (data extracted from another region's ROM).
"""
import os
import re
import sys

DIRECTIVES = [
    (re.compile(r'^(\s*)\.word\b'), r'\1.long'),
    (re.compile(r'^(\s*)\.align\b'), r'\1.p2align'),
]
INCLUDE = re.compile(r'^\s*\.include\s+"([^"]+)"')
GLOBAL = re.compile(r'^\s*\.global\s+(\w+)')
INCBIN = re.compile(r'^(\s*\.incbin\s+)"([^"]+)"')
ROOT = None


def convert(path, out, symbols, seen):
    with open(path, encoding='utf-8') as f:
        for line in f:
            # Strip '@' comments (no string in the sound data contains '@')
            line = line.split('@', 1)[0].rstrip()
            if not line:
                continue

            m = INCLUDE.match(line)
            if m:
                inc = m.group(1)
                # Macro / constant definitions are only needed once per object
                if inc in seen:
                    continue
                seen.add(inc)
                convert(inc, out, symbols, seen)
                continue

            for pattern, repl in DIRECTIVES:
                line = pattern.sub(repl, line)

            m = INCBIN.match(line)
            if m and ROOT and os.path.exists(os.path.join(ROOT, m.group(2))):
                line = '%s"%s"%s' % (m.group(1), os.path.join(ROOT, m.group(2)), line[m.end():])

            m = GLOBAL.match(line)
            if m:
                symbols.append(m.group(1))

            out.append(line)


def main():
    global ROOT
    src, dst = sys.argv[1], sys.argv[2]
    underscore = '--underscore' in sys.argv[3:]
    if '--root' in sys.argv[3:]:
        ROOT = sys.argv[sys.argv.index('--root') + 1]
    out = []
    symbols = []
    convert(src, out, symbols, set())

    if underscore:
        for sym in symbols:
            out.append('\t.global _%s' % sym)
            out.append('\t.set _%s, %s' % (sym, sym))

    with open(dst, 'w', encoding='utf-8') as f:
        f.write('\n'.join(out) + '\n')


if __name__ == '__main__':
    main()
