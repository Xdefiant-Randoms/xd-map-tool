import os
import struct
import sys

from cw_mem import Game, GFX_MAP_SIZE


def main():
    out = sys.argv[1]
    prefix = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x10000
    os.makedirs(os.path.join(out, 'targets'), exist_ok=True)
    game = Game()
    slot = game.gfx_map()
    header = game.read(slot, GFX_MAP_SIZE)
    open(os.path.join(out, 'header.bin'), 'wb').write(header)
    name_ptr = struct.unpack_from('<Q', header, 0)[0]
    lines = [f'pid {game.pid} base 0x{game.base:X} gfx_map slot 0x{slot:X} name@0 {game.cstr(name_ptr) if game.readable(name_ptr) else "?"}']
    for off in range(0, GFX_MAP_SIZE - 7, 8):
        target = struct.unpack_from('<Q', header, off)[0]
        if target < 0x10000 or target > 0x7FFFFFFFFFFF:
            continue
        region = game.region(target)
        if not region:
            continue
        rbase, rsize, protect = region
        available = rbase + rsize - target
        size = min(prefix, available)
        data = game.read(target, size) or b''
        after = struct.unpack_from('<II', header, off + 8) if off + 16 <= GFX_MAP_SIZE else (0, 0)
        inside_exe = game.base <= target < game.base + game.size
        lines.append(f'+0x{off:04X} -> 0x{target:X} region_left 0x{available:X} prot 0x{protect:X}{" EXE" if inside_exe else ""} '
                     f'next_u32 {after[0]} {after[1]} head {data[:16].hex()}')
        open(os.path.join(out, 'targets', f'{off:04X}.bin'), 'wb').write(data)
    open(os.path.join(out, 'pointers.txt'), 'w').write('\n'.join(lines) + '\n')
    print(f'{len(lines) - 1} pointers saved to {out}')


if __name__ == '__main__':
    main()
