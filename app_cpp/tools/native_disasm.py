"""研究工具（B-054）：反汇编游戏原生函数（BaseCardObject / kardsGameState …）的实现，把对象偏移标成属性名、
rip 相对地址处的字符串常量读出来。离线模拟器（sim/）照这些结果重写原生函数，结论写在 docs/SIMULATOR.md 第 1.6 节。

需要游戏在运行（只读进程内存）和同一次运行导出的 --dump-sim-data（用其中原生函数 UFunction 的地址），以及 capstone。
用法：python app_cpp/tools/native_disasm.py <sim_data.json> <类> [函数,函数… | ALL] [输出.json]
UFunction 的原生入口 @+0xD8 是参数解析 thunk；实现体取 thunk 里调用的、不是各 thunk 共用辅助函数的最后一个目标。
"""
import collections
import ctypes
import ctypes.wintypes as W
import json
import re
import struct
import subprocess
import sys

import capstone

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.ReadProcessMemory.argtypes = [W.HANDLE, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]


def find_pid():
    out = subprocess.run(["tasklist", "/fo", "csv", "/nh"], capture_output=True, text=True).stdout
    for ln in out.splitlines():
        parts = [x.strip('"') for x in ln.split('","')]
        if parts and parts[0].lower() == "kards-win64-shipping.exe":
            return int(parts[1])
    raise SystemExit("游戏没在运行")


class Mem:
    def __init__(self, pid):
        self.h = k32.OpenProcess(0x0010 | 0x0400, False, pid)

    def rd(self, a, n):
        b = ctypes.create_string_buffer(n); got = ctypes.c_size_t()
        if not k32.ReadProcessMemory(self.h, a, b, n, ctypes.byref(got)):
            raise IOError(hex(a))
        return b.raw

    def u64(self, a):
        return struct.unpack("<Q", self.rd(a, 8))[0]


def main():
    data, cls = sys.argv[1], sys.argv[2]
    want = sys.argv[3] if len(sys.argv) > 3 else "ALL"
    outp = sys.argv[4] if len(sys.argv) > 4 else None
    d = json.load(open(data, encoding="utf-8"))
    props, c = {}, cls
    while c and c in d.get("native_classes", {}):
        for p in d["native_classes"][c]["props"]:
            props.setdefault(p["offset"], p["name"])
        c = d["native_classes"][c].get("super")
    addr = {v.split(".", 1)[1]: int(k, 16) for k, v in d["sym"].items() if v.startswith("Function " + cls + ".")}
    for fn, f in (d.get("native_classes", {}).get(cls, {}).get("funcs") or {}).items():   # 原生类自己的函数表（含没被字节码直接引用的事件）
        if f.get("addr"):
            addr.setdefault(fn, int(f["addr"], 16))
    m = Mem(find_pid())
    md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)

    def dis(a, n=3000, maxins=400, stop_ret=False):
        out = []
        for i in md.disasm(m.rd(a, n), a):
            if i.mnemonic == "int3":
                break
            out.append(i)
            if (stop_ret and i.mnemonic == "ret") or len(out) >= maxins:
                break
        return out

    def calls_of(fa):
        return [int(i.op_str, 16) for i in dis(m.u64(fa + 0xD8), 1200, 200, True) if i.mnemonic == "call" and i.op_str.startswith("0x")]

    freq = collections.Counter(c2 for fa in addr.values() for c2 in set(calls_of(fa)))
    helpers = {c2 for c2, n in freq.items() if n > 6}

    def ann(i):
        s = re.sub(r"\[(r\w+) \+ (0x[0-9a-f]+)\]",
                   lambda mm: mm.group(0) + (" <%s>" % props[int(mm.group(2), 16)] if mm.group(1) != "rsp" and int(mm.group(2), 16) in props else ""),
                   i.op_str)
        mm = re.search(r"\[rip \+ (0x[0-9a-f]+)\]", i.op_str)
        if mm:
            ta = i.address + i.size + int(mm.group(1), 16)
            s += "   ; =%x" % ta
            try:
                raw = m.rd(ta, 96)
                ws = raw.decode("utf-16le", "replace").split("\x00")[0]
                a8 = raw.split(b"\x00")[0]
                if len(ws) >= 2 and all(32 <= ord(ch) < 127 for ch in ws):
                    s += ' L"%s"' % ws
                elif len(a8) >= 3 and all(32 <= ch < 127 for ch in a8):
                    s += ' "%s"' % a8.decode()
            except IOError:
                pass
        return "%x %s %s" % (i.address, i.mnemonic, s)

    # 虚表：BlueprintNativeEvent 的 thunk 经虚表调 _Implementation（call [rax + 偏移]）。蓝图类与原生父类共用 C++ 虚表，
    # 取符号表里任意一个该类（或其蓝图子类）的对象读虚表指针
    vtable = None
    for k, v in d["sym"].items():
        if " " in v and "Default__" in v and v.split(" ", 1)[0] in d.get("classes", {}):
            c = v.split(" ", 1)[0]
            ok = False
            while c:
                if c == cls:
                    ok = True
                    break
                c = (d["classes"].get(c) or d.get("native_classes", {}).get(c) or {}).get("super")
            if ok:
                try:
                    vtable = m.u64(int(k, 16))
                    break
                except IOError:
                    pass
    if vtable is None:
        # 退路：在类对象（UClass）里找类默认对象指针——指向的对象的 ClassPrivate（UObject +0x10）就是这个类
        cls_ptr = next((int(k, 16) for k, v in d["sym"].items() if v.endswith("." + cls) and v.split(" ", 1)[0] in ("Class",)), None)
        if cls_ptr:
            blob = m.rd(cls_ptr, 0x400)
            for off in range(0, 0x400, 8):
                q = struct.unpack_from("<Q", blob, off)[0]
                if q < 0x10000 or q >> 48:
                    continue
                try:
                    if m.u64(q + 0x10) == cls_ptr:
                        vtable = m.u64(q)
                        break
                except IOError:
                    continue
    print("vtable", hex(vtable) if vtable else None, file=sys.stderr)

    def virt_target(fa):
        for i in dis(m.u64(fa + 0xD8), 1200, 200, True):
            mm = re.match(r"qword ptr \[r(?:ax|dx|cx|8|9|10|11) \+ (0x[0-9a-f]+)\]$", i.op_str)
            if i.mnemonic == "call" and mm and vtable:
                return m.u64(vtable + int(mm.group(1), 16))
        return None

    names = sorted(addr) if want == "ALL" else want.split(",")
    res = {}
    for nm in names:
        if nm not in addr:
            continue
        vt = virt_target(addr[nm])          # 有虚表调用（BlueprintNativeEvent → _Implementation）时以它为准
        tgt = [vt] if vt else [c2 for c2 in calls_of(addr[nm]) if c2 not in helpers]
        res[nm] = [ann(i) for i in dis(tgt[-1])] if tgt else []
    if outp:
        json.dump(res, open(outp, "w", encoding="utf-8"), indent=1, ensure_ascii=False)
        print("wrote", outp, len(res))
    else:
        for nm, lines in res.items():
            print("==", nm)
            print("\n".join(lines))


if __name__ == "__main__":
    main()
