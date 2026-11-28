#!/usr/bin/env python3
"""Check that a kernel module built on the Mac fits the phone's kernel
(docs/GPU-DRIVER.md K4m).

  kmod-abi.py symvers PHONE.ko OUT.symvers
      Write a Module.symvers-style file from PHONE.ko's __versions (the CRCs
      the running kernel expects), for KBUILD_EXTRA_SYMBOLS=.
  kmod-abi.py compare A.ko B.ko
      vermagic, and the symbol CRCs that differ between the two modules.
  kmod-abi.py layout KERNEL.btf MODULE.ko
      Every struct/union MODULE.ko's DWARF describes against the kernel's
      BTF (/sys/kernel/btf/vmlinux): size and member offsets.

The phone side: adb pull /vendor_dlkm/lib/modules/powervr-t8015.ko and
/sys/kernel/btf/vmlinux. Needs llvm-dwarfdump (Homebrew LLVM) for layout.
"""
import re
import struct
import subprocess
import sys

DWARFDUMP = '/opt/homebrew/opt/llvm/bin/llvm-dwarfdump'


def elf_sections(path):
    d = open(path, 'rb').read()
    shoff, = struct.unpack_from('<Q', d, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', d, 0x3a)
    hdrs = [struct.unpack_from('<IIQQQQ', d, shoff + i * shentsize) for i in range(shnum)]
    stro = hdrs[shstrndx][4]
    out = {}
    for name, typ, flags, addr, off, size in hdrs:
        n = d[stro + name:d.index(b'\0', stro + name)].decode()
        out[n] = d[off:off + size]
    return out


def versions(path):
    s = elf_sections(path)
    v = s.get('__versions', b'')
    crcs = {}
    for i in range(0, len(v), 64):	# struct modversion_info: u64 crc, char name[56]
        crc, = struct.unpack_from('<Q', v, i)
        crcs[v[i + 8:i + 64].split(b'\0')[0].decode()] = crc & 0xffffffff
    vermagic = [x.decode() for x in s.get('.modinfo', b'').split(b'\0') if x.startswith(b'vermagic=')]
    return crcs, vermagic


def cmd_symvers(ko, out):
    crcs, _ = versions(ko)
    with open(out, 'w') as o:
        for n, c in sorted(crcs.items()):
            o.write('0x%08x\t%s\tvmlinux\tEXPORT_SYMBOL\t\n' % (c, n))
    print('%d symbols from %s into %s' % (len(crcs), ko, out))


def cmd_compare(a_ko, b_ko):
    a, va = versions(a_ko)
    b, vb = versions(b_ko)
    print('A', va, len(a), 'symbols')
    print('B', vb, len(b), 'symbols')
    common = sorted(set(a) & set(b))
    diff = [n for n in common if a[n] != b[n]]
    print('%d common, %d differ' % (len(common), len(diff)))
    for n in diff[:40]:
        print('  %-40s %08x %08x' % (n, a[n], b[n]))
    for label, only in (('A', set(a) - set(b)), ('B', set(b) - set(a))):
        if only:
            print('only in %s: %s' % (label, ' '.join(sorted(only))))
    return 1 if diff or set(a) != set(b) else 0


def btf_structs(path):
    d = open(path, 'rb').read()
    magic, ver, flags, hdr_len, type_off, type_len, str_off, str_len = \
        struct.unpack_from('<HBBIIIII', d, 0)
    if magic != 0xeb9f:
        sys.exit('%s: not BTF' % path)
    t0, s0 = hdr_len + type_off, hdr_len + str_off

    def name(off):
        return d[s0 + off:d.index(b'\0', s0 + off)].decode()
    # bytes after the 12-byte header, per kind (vlen entries where it applies)
    fixed = {1: 4, 3: 12, 14: 4, 17: 4}
    per_vlen = {4: 12, 5: 12, 6: 8, 13: 8, 15: 12, 19: 12}
    out = {}
    p, end = t0, t0 + type_len
    while p < end:
        name_off, info, size = struct.unpack_from('<III', d, p)
        p += 12
        kind, vlen, kflag = (info >> 24) & 0x1f, info & 0xffff, info >> 31
        if kind in (4, 5):
            mem = {}
            for i in range(vlen):
                mn, mt, moff = struct.unpack_from('<III', d, p + 12 * i)
                mem[name(mn)] = moff & 0xffffff if kflag else moff
            if name(name_off):
                out.setdefault(('struct' if kind == 4 else 'union', name(name_off)),
                               []).append((size, mem))
        p += fixed.get(kind, 0) + per_vlen.get(kind, 0) * vlen
    return out


def dwarf_structs(ko):
    txt = subprocess.run([DWARFDUMP, '--debug-info', ko], capture_output=True, text=True,
                         check=True).stdout
    nodes, stack, cur = [], [], None
    for line in txt.split('\n'):
        m = re.match(r'^0x[0-9a-f]+:(\s+)(DW_TAG_\w+)', line)
        if m:
            indent, tag = len(m.group(1)), m.group(2)
            while stack and stack[-1][0] >= indent:
                stack.pop()
            cur = {'tag': tag, 'attrs': {}, 'children': []}
            if stack:
                stack[-1][1]['children'].append(cur)
            stack.append((indent, cur))
            if tag in ('DW_TAG_structure_type', 'DW_TAG_union_type'):
                nodes.append(cur)
            continue
        m = re.match(r'^\s+(DW_AT_\w+)\s+\((.*)\)\s*$', line)
        if m and cur is not None:
            cur['attrs'][m.group(1)] = m.group(2)
    res = {}
    for node in nodes:
        a = node['attrs']
        if 'DW_AT_name' not in a or 'DW_AT_declaration' in a:
            continue
        mem = {}
        for c in node['children']:
            if c['tag'] != 'DW_TAG_member':
                continue
            ca = c['attrs']
            if 'DW_AT_data_bit_offset' in ca:
                off = int(ca['DW_AT_data_bit_offset'], 0)
            else:
                off = int(ca.get('DW_AT_data_member_location', '0'), 0) * 8
            mem[ca.get('DW_AT_name', '""').strip('"')] = off
        kind = 'struct' if node['tag'] == 'DW_TAG_structure_type' else 'union'
        res[(kind, a['DW_AT_name'].strip('"'))] = (int(a.get('DW_AT_byte_size', '0'), 0), mem)
    return res


def cmd_layout(btf_path, ko):
    btf = btf_structs(btf_path)
    ok = bad = private = 0
    for k, (size, mem) in sorted(dwarf_structs(ko).items()):
        if k not in btf:
            private += 1
            continue
        if any(s == size and all(mem.get(m) == o for m, o in bm.items() if m) for s, bm in btf[k]):
            ok += 1
            continue
        bad += 1
        s, bm = btf[k][0]
        diffs = [(m, mem.get(m), o) for m, o in bm.items() if m and mem.get(m) != o][:6]
        print('DIFFER %s %s: module %d bytes, kernel %s; (member, module bit, kernel bit) %s'
              % (k[0], k[1], size, [c[0] for c in btf[k]], diffs))
    print('%d match, %d differ, %d not in the kernel BTF (module-private)' % (ok, bad, private))
    print('(a driver the kernel also builds in, e.g. its own powervr, shows its structs as differing)')


if __name__ == '__main__':
    cmds = {'symvers': (cmd_symvers, 2), 'compare': (cmd_compare, 2), 'layout': (cmd_layout, 2)}
    if len(sys.argv) < 2 or sys.argv[1] not in cmds or len(sys.argv) != 2 + cmds[sys.argv[1]][1]:
        sys.exit(__doc__)
    sys.exit(cmds[sys.argv[1]][0](*sys.argv[2:]) or 0)
