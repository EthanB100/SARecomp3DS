"""Minimal CIA -> NCCH -> ExHeader dumper (unencrypted CIAs only).

Usage: python -I ciainfo.py file.cia [--services play|hwtest]
  --services: also check the access list (tools/packaging/build_cia.sh passes it): play, the play app, must ask
  for exactly the 15 services of cia/sarecomp3ds.rsf; hwtest, the hardware test, for those 11 without the update
  check's ac:u, am:net, soc:U and ssl:C. Any other list stops with an error."""
import struct, sys

SERVICES_HWTEST = ['APT:U', 'cfg:u', 'dsp::DSP', 'fs:USER', 'gsp::Gpu', 'gsp::Lcd', 'hid:USER', 'ir:rst', 'mcu::HWC',
                   'ptm:sysm', 'ptm:u']
SERVICES = {'hwtest': SERVICES_HWTEST, 'play': SERVICES_HWTEST + ['ac:u', 'am:net', 'soc:U', 'ssl:C']}

def al(x, a=64):
    return (x + a - 1) & ~(a - 1)

args = sys.argv[1:]
expect = None
if '--services' in args:
    i = args.index('--services')
    if i + 1 >= len(args) or args[i + 1] not in SERVICES:
        sys.exit('ciainfo: --services needs play or hwtest')
    expect = args[i + 1]
    del args[i:i + 2]
if len(args) != 1:
    sys.exit(__doc__)
d = open(args[0], 'rb').read()
hdr, typ, ver, certsz, tiksz, tmdsz, metasz, contsz = struct.unpack_from('<IHHIIIIQ', d, 0)
off = al(hdr) + al(certsz) + al(tiksz) + al(tmdsz)
print('CIA header %#x cert %#x tik %#x tmd %#x meta %#x content %#x (content at %#x)' % (hdr, certsz, tiksz, tmdsz, metasz, contsz, off))
tmd = al(hdr) + al(certsz) + al(tiksz)
sigtype = struct.unpack_from('>I', d, tmd)[0]
sigsz = {0x10003: 0x200 + 0x3C, 0x10004: 0x100 + 0x3C, 0x10005: 0x3C + 0x40}[sigtype]
th = tmd + 4 + sigsz
tid = struct.unpack_from('>Q', d, th + 0x4C)[0]
tver = struct.unpack_from('>H', d, th + 0x9C)[0]
ncnt = struct.unpack_from('>H', d, th + 0x9E)[0]
print('TMD title id %016X version %d contents %d' % (tid, tver, ncnt))
cchunk = th + 0xC4 + 64 * 0x24
for i in range(ncnt):
    cid, cidx, ctype, csize = struct.unpack_from('>IHHQ', d, cchunk + i * 0x30)
    print('  content id %08x idx %d type %#x (encrypted=%d) size %#x' % (cid, cidx, ctype, ctype & 1, csize))
n = off
assert d[n + 0x100:n + 0x104] == b'NCCH', d[n + 0x100:n + 0x104]
pid = struct.unpack_from('<Q', d, n + 0x118)[0]
flags = d[n + 0x188:n + 0x190]
print('NCCH program id %016X productcode %s flags %s' % (pid, d[n + 0x150:n + 0x160].rstrip(b'\0'), flags.hex()))
exefs_off, exefs_sz = struct.unpack_from('<II', d, n + 0x1A0)
e = n + 0x200
name = d[e:e + 8].rstrip(b'\0')
sciflag = d[e + 0xD]
def seg(o):
    return struct.unpack_from('<III', d, e + o)
t = seg(0x10); stack = struct.unpack_from('<I', d, e + 0x1C)[0]; r = seg(0x20); dt = seg(0x30)
bss = struct.unpack_from('<I', d, e + 0x3C)[0]
print('ExHeader name %s flag %#x (compress=%d sd=%d)' % (name, sciflag, sciflag & 1, (sciflag >> 1) & 1))
print('  text addr %#x pages %#x size %#x | ro %#x pages %#x size %#x | data %#x pages %#x size %#x | bss %#x stack %#x' % (t + r + dt + (bss, stack)))
deps = [struct.unpack_from('<Q', d, e + 0x40 + 8 * i)[0] for i in range(0x30)]
print('  dependencies: %d' % sum(1 for x in deps if x))
a = e + 0x200
core = struct.unpack_from('<I', d, a + 8)[0]
f1, f2, f0, prio = d[a + 0xC], d[a + 0xD], d[a + 0xE], struct.unpack_from('<b', d, a + 0xF)[0]
print('  coreVersion %d | L2 %d 804MHz %d | n3ds mode %d | ideal %d affinity %d o3ds mode %d | prio %#x' % (core, f1 & 1, (f1 >> 1) & 1, f2 & 0xF, f0 & 3, (f0 >> 2) & 3, f0 >> 4, prio))
print('  reslimit[0] (MaxCpu) %#x  category %d' % (d[a + 0x10], d[a + 0x16F]))
fsacc = struct.unpack_from('<Q', d, a + 0x30 + 0x18)[0] & 0xFFFFFFFFFFFFFF
print('  fs access %#x otherattr %#x' % (fsacc, d[a + 0x30 + 0x1F]))
svcs = [d[a + 0x50 + 8 * i:a + 0x58 + 8 * i].rstrip(b'\0').decode() for i in range(34)]
print('  services (%d): %s' % (sum(1 for s in svcs if s), ' '.join(s for s in svcs if s)))
if expect:
    have, want = sorted(s for s in svcs if s), sorted(SERVICES[expect])
    if have != want:
        sys.exit('error: the access list is not the %s list of %d services: extra %s, missing %s' % (
            expect, len(want), sorted(set(have) - set(want)) or 'none', sorted(set(want) - set(have)) or 'none'))
    print('  services: the %s list, %d of 34' % (expect, len(want)))
k = e + 0x370
descs = struct.unpack_from('<28I', d, k)
allowed = []
for x in descs:
    if x == 0xFFFFFFFF:
        continue
    if (x >> 20) == 0xFFE:
        print('  IO page map %#010x' % x)
    elif (x >> 21) == 0x7FC:
        print('  range map %#010x' % x)
    elif (x >> 23) == 0x1FE:
        print('  kernel flags %#x (core2=%d memtype=%d)' % (x & 0x7FFFFF, (x >> 13) & 1, (x >> 8) & 0xF))
    elif (x >> 25) == 0x7F:
        print('  handle table size %#x' % (x & 0x3FF))
    elif (x >> 25) == 0x7E:
        print('  kernel release %d.%d' % ((x >> 8) & 0xFF, x & 0xFF))
    elif (x >> 27) == 0x1E:
        idx = (x >> 24) & 7
        for b in range(24):
            if x & (1 << b):
                allowed.append(idx * 24 + b)
    else:
        print('  desc %#010x' % x)
print('  svcs allowed: %d (max id %#x)' % (len(allowed), max(allowed) if allowed else 0))
arm9 = d[e + 0x3F0:e + 0x400]
print('  arm9 caps %#x descver %d' % (struct.unpack_from('<Q', arm9, 0)[0], arm9[15]))
ad = e + 0x400 + 0x200
print('AccessDesc: ideal mask %d affinity %d o3ds %d n3ds %d L2/clk %#x' % (d[ad + 0xE] & 3, (d[ad + 0xE] >> 2) & 3, d[ad + 0xE] >> 4, d[ad + 0xD] & 0xF, d[ad + 0xC]))
es = n + exefs_off * 0x200
for i in range(10):
    fn = d[es + i * 16:es + i * 16 + 8].rstrip(b'\0')
    fo, fsz = struct.unpack_from('<II', d, es + i * 16 + 8)
    if fn:
        print('ExeFS %-8s off %#x size %#x' % (fn.decode(), fo, fsz))
# The code region: text, rodata, data and bss are mapped from 0x00100000 up to at most 0x04000000
# (0x03F00000 bytes = 64,512 KiB with SpecialMemoryArrange false; the IPC buffer mapping area follows).
# The linker refuses a larger image (source/platform/3ds/image_limit.ld); this checks the CIA itself.
CODE_END = 0x04000000
img_end = dt[0] + dt[2] + bss
img_end_pg = (img_end + 0xFFF) & ~0xFFF
spare = (CODE_END - img_end_pg) // 1024
print('code region: image %#x .. %#x (%d KiB, end of bss in pages %#x), limit %#x: %s' % (
    t[0], img_end, (img_end - t[0]) >> 10, img_end_pg, CODE_END,
    'ok, %d KiB to spare' % spare if spare >= 0 else 'TOO LARGE by %d KiB' % -spare))
if img_end_pg > CODE_END:
    sys.exit('error: the program image ends past 0x04000000, the end of the 3DS code region')
# The Old 3DS memory mode (APPMEMTYPE): after the image's pages and the initial stack, the boot
# (source/platform/3ds/hwsys.c __system_allocateHeaps) needs the emulated RAM (16 MiB), the 4 KiB guard gap,
# the Old 3DS heap (SA_HEAP_MB_O3DS: 16 MiB with the GPU vertex path) and 8 MiB of linear memory; with less
# it refuses to run ("Not enough memory"). The release's tables need the New 3DS.
O3DS_MB = {0: 64, 2: 96, 3: 80, 4: 72, 5: 32}.get(f0 >> 4)
O3DS_NEED = (16 << 20) + 0x1000 + (16 << 20) + (8 << 20)
if O3DS_MB:
    image = img_end_pg - t[0]
    room = (O3DS_MB << 20) - O3DS_NEED - stack  # the largest image that fits
    if image > room:
        print('Old 3DS: will refuse to run (image %d KiB; the %d MB mode needs about %d MiB or less)' % (
            image >> 10, O3DS_MB, (room + (1 << 19)) >> 20))
