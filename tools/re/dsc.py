"""dyld shared cache helpers: images, address mapping, Mach-O sections, arm64 disassembly."""
import functools
import glob
import mmap
import os
import pickle
import struct

import capstone

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DIR = os.path.join(REPO, ".cache", "ios", "dyld")


class Cache:
    def __init__(self, main=os.path.join(DIR, "dyld_shared_cache_arm64")):
        self.path = main
        self.files = {}
        self.maps = []          # (va, size, file path, file offset)
        self.main = self._open(main)
        hdr = self.main
        self.magic = bytes(hdr[:16])
        self.header_size = struct.unpack_from("<I", hdr, 0x10)[0]
        self._add_maps(main, hdr)
        sc_off, sc_cnt = struct.unpack_from("<II", hdr, 0x188)
        # iOS 16: {uuid[16], cacheVMOffset u64, fileSuffix[32]} entries
        esize = 56 if any(not p[len(main):].lstrip(".").isdigit()
                          for p in glob.glob(main + ".*")) else 24
        for i in range(sc_cnt):
            e = sc_off + i * esize
            suffix = (bytes(hdr[e + 24:e + 56]).split(b"\0")[0].decode()
                      if esize == 56 else ".%02d" % (i + 1))
            if os.path.exists(main + suffix):
                self._add_maps(main + suffix, self._open(main + suffix))
        self.img_off, self.img_cnt = struct.unpack_from("<II", hdr, 0x1c0)

    def _open(self, path):
        f = open(path, "rb")
        m = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
        self.files[path] = m
        return m

    def _add_maps(self, path, m):
        off, cnt = struct.unpack_from("<II", m, 0x10)
        for i in range(cnt):
            va, size, fo, _, _ = struct.unpack_from("<QQQII", m, off + 32 * i)
            self.maps.append((va, size, path, fo))

    def v2f(self, va):
        for mva, size, path, fo in self.maps:
            if mva <= va < mva + size:
                return self.files[path], fo + va - mva
        raise KeyError(hex(va))

    def rd(self, va, n):
        m, o = self.v2f(va)
        return bytes(m[o:o + n])

    def u32(self, va): return struct.unpack("<I", self.rd(va, 4))[0]
    def u64(self, va): return struct.unpack("<Q", self.rd(va, 8))[0]

    def cstr(self, va, n=256):
        b = self.rd(va, n)
        return b[:b.find(b"\0")].decode("latin1")

    @functools.lru_cache()
    def images(self):
        out = []
        for i in range(self.img_cnt):
            va, _, _, poff, _ = struct.unpack_from("<QQQII", self.main, self.img_off + 32 * i)
            p = bytes(self.main[poff:poff + 512])
            out.append((p[:p.find(b"\0")].decode(), va))
        return out

    def find(self, sub):
        return [(p, va) for p, va in self.images() if sub in p]

    def segments(self, base):
        hdr = self.rd(base, 32)
        ncmds, sizeofcmds = struct.unpack_from("<II", hdr, 16)
        lc = self.rd(base + 32, sizeofcmds)
        off, segs = 0, []
        for _ in range(ncmds):
            cmd, size = struct.unpack_from("<II", lc, off)
            if cmd == 0x19:
                name = lc[off + 8:off + 24].rstrip(b"\0").decode()
                vmaddr, vmsize = struct.unpack_from("<2Q", lc, off + 24)
                nsect = struct.unpack_from("<I", lc, off + 64)[0]
                sects = [(lc[off + 72 + 80 * j:off + 88 + 80 * j].rstrip(b"\0").decode(),
                          *struct.unpack_from("<QQ", lc, off + 72 + 80 * j + 32)) for j in range(nsect)]
                segs.append((name, vmaddr, vmsize, sects))
            off += size
        return segs

    def section(self, base, seg, sect):
        for name, _, _, sects in self.segments(base):
            if name == seg:
                for s, a, sz in sects:
                    if s == sect:
                        return a, sz
        raise KeyError((seg, sect))

    @functools.lru_cache()
    def local_symbols(self, image_path):
        """{address: name} from the .symbols file (the cache's local symbols)."""
        sym = self.path + ".symbols"
        m = self.files.get(sym) or self._open(sym)
        lso, lss = struct.unpack_from("<QQ", m, 0x48)
        nl_off, nl_cnt, st_off, st_size, en_off, en_cnt = struct.unpack_from("<6I", m, lso)
        base = dict(self.images())[image_path]
        cache_base = min(va for va, _, p, _ in self.maps if p == self.path)
        out = {}
        for i in range(en_cnt):
            dyoff, start, cnt = struct.unpack_from("<QII", m, lso + en_off + 16 * i)
            if dyoff != base - cache_base:
                continue
            for j in range(start, start + cnt):
                strx, ntype, sect, desc, value = struct.unpack_from("<IBBHQ", m, lso + nl_off + 16 * j)
                if value:
                    s = m[lso + st_off + strx:lso + st_off + strx + 512]
                    out[value] = bytes(s[:s.find(b"\0")]).decode("latin1")
            break
        return out

    def insns(self, image_path):
        """[(addr, mnemonic, op_str)] of an image's __text, cached in .cache/re/."""
        name = os.path.basename(image_path)
        cache = os.path.join(REPO, ".cache", "re", "dsc-%s.pkl" % name)
        if os.path.exists(cache):
            return pickle.load(open(cache, "rb"))
        base = dict(self.images())[image_path]
        a, sz = self.section(base, "__TEXT", "__text")
        ins = [(i.address, i.mnemonic, i.op_str) for i in md.disasm(self.rd(a, sz), a)]
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        pickle.dump(ins, open(cache, "wb"))
        return ins


md = capstone.Cs(capstone.CS_ARCH_ARM64, capstone.CS_MODE_ARM)
md.skipdata = True


def dis(c, va, n=40):
    for i in md.disasm(c.rd(va, 4 * n), va):
        print("%x  %-8s %s" % (i.address, i.mnemonic, i.op_str))
