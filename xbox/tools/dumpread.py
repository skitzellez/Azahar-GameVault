# dumpread.py <dmp> <pdb folder>: exception, module + offset, and code addresses found on the crashing thread's stack
import sys, struct, ctypes, os
from ctypes import wintypes
d = open(sys.argv[1], 'rb').read()
sig, ver, nstreams, rva = struct.unpack_from('<IIII', d, 0)
streams = {}
for i in range(nstreams):
    t, size, r = struct.unpack_from('<III', d, rva + i * 12); streams[t] = (r, size)
def utf16(r):
    n = struct.unpack_from('<I', d, r)[0]; return d[r + 4:r + 4 + n].decode('utf-16le')
mods = []
r, _ = streams[4]; n = struct.unpack_from('<I', d, r)[0]
for i in range(n):
    o = r + 4 + i * 108
    base, size = struct.unpack_from('<QI', d, o); name = utf16(struct.unpack_from('<I', d, o + 20)[0])
    mods.append((base, size, os.path.basename(name)))
def where(a):
    for b, s, nm in mods:
        if b <= a < b + s: return nm, a - b
    return None, a
r, _ = streams[6]
tid = struct.unpack_from('<I', d, r)[0]
code, flags, rec, addr, nparams = struct.unpack_from('<IIQQI', d, r + 8)
params = struct.unpack_from('<15Q', d, r + 8 + 32)
print('exception %08x at %s+0x%x thread %d params %s' % (code, *where(addr), tid, [hex(x) for x in params[:nparams]]))
# memory ranges (Memory64List = 9, MemoryList = 5)
mem = []
if 9 in streams:
    r, _ = streams[9]; cnt, base_rva = struct.unpack_from('<QQ', d, r); off = base_rva
    for i in range(cnt):
        start, size = struct.unpack_from('<QQ', d, r + 16 + i * 16); mem.append((start, size, off)); off += size
def read(a, n):
    for s, sz, off in mem:
        if s <= a and a + n <= s + sz: return d[off + a - s: off + a - s + n]
# thread list: find the crashing thread's stack pointer from its context
r, _ = streams[3]; n = struct.unpack_from('<I', d, r)[0]; rsp = None
for i in range(n):
    o = r + 4 + i * 48
    t = struct.unpack_from('<I', d, o)[0]
    if t == tid:
        stk_start, stk_size = struct.unpack_from('<QI', d, o + 24); ctx_size, ctx_rva = struct.unpack_from('<II', d, o + 40)
        rsp = struct.unpack_from('<Q', d, ctx_rva + 0x98)[0]; rip = struct.unpack_from('<Q', d, ctx_rva + 0xF8)[0]
print('rip', where(rip) if rsp else None)
dbg = ctypes.WinDLL('dbghelp.dll'); proc = wintypes.HANDLE(0x1234)
dbg.SymSetOptions(0x2 | 0x10); dbg.SymInitializeW(proc, ctypes.c_wchar_p(sys.argv[2]), False)
exe = [m for m in mods if m[2].lower() == 'azahar.exe'][0]
dbg.SymLoadModuleExW.restype = ctypes.c_uint64
dbg.SymLoadModuleExW(proc, None, ctypes.c_wchar_p(os.path.join(sys.argv[2], 'azahar.exe')), None, ctypes.c_uint64(exe[0]), exe[1], None, 0)
class SYM(ctypes.Structure):
    _fields_ = [('SizeOfStruct', ctypes.c_ulong), ('TypeIndex', ctypes.c_ulong), ('Reserved', ctypes.c_uint64 * 2), ('Index', ctypes.c_ulong), ('Size', ctypes.c_ulong), ('ModBase', ctypes.c_uint64), ('Flags', ctypes.c_ulong), ('Value', ctypes.c_uint64), ('Address', ctypes.c_uint64), ('Register', ctypes.c_ulong), ('Scope', ctypes.c_ulong), ('Tag', ctypes.c_ulong), ('NameLen', ctypes.c_ulong), ('MaxNameLen', ctypes.c_ulong), ('Name', ctypes.c_char * 512)]
def name(a):
    s = SYM(); s.SizeOfStruct = 88; s.MaxNameLen = 500; disp = ctypes.c_uint64()
    if dbg.SymFromAddr(proc, ctypes.c_uint64(a), ctypes.byref(disp), ctypes.byref(s)): return '%s+0x%x' % (s.Name.decode(), disp.value)
    return ''
stack = read(rsp, stk_start + stk_size - rsp) or b''
print('stack bytes', len(stack))
shown = 0
for i in range(0, len(stack) - 8, 8):
    v = struct.unpack_from('<Q', stack, i)[0]; m, off = where(v)
    if m and (m.lower().endswith('.exe') or m.lower().endswith('.dll')) and off > 0x1000:
        print('  %-24s +0x%-8x %s' % (m, off, name(v) if m.lower() == 'azahar.exe' else ''))
        shown += 1
        if shown > 400: break
