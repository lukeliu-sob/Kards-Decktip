"""Kismet 字节码精确解码（内存格式：对象 / 属性引用是 8 字节指针，FName 是 12 字节，名字由导出按偏移解析好）。

和 app_cpp/tools/kismet.py 的区别：保留虚拟机需要的全部信息（变量种类、上下文、类型转换种类、结构体成员、委托），
不做“好读”的折叠。节点都是 tuple，第一个元素是种类，见 Decoder.expr 里各分支。
"""
import struct


class DecodeError(Exception):
    pass


def prop_name(sym):
    """'[IntProperty] Foo' → 'Foo'"""
    return sym.split("] ", 1)[1] if sym.startswith("[") else sym


def sym_tail(sym):
    """'Function KismetMathLibrary.Less_IntInt' → ('KismetMathLibrary', 'Less_IntInt')；对象 / 类同理取最后一段"""
    full = sym.split(" ", 1)[1] if " " in sym else sym
    owner, _, name = full.rpartition(".")
    return owner.rsplit("/", 1)[-1], name


class Decoder:
    def __init__(self, b, names, sym):
        self.b, self.names, self.sym, self.p = b, names, sym, 0

    def u8(self):
        v = self.b[self.p]; self.p += 1; return v

    def u16(self):
        v = struct.unpack_from("<H", self.b, self.p)[0]; self.p += 2; return v

    def i32(self):
        v = struct.unpack_from("<i", self.b, self.p)[0]; self.p += 4; return v

    def ptr(self):
        v = struct.unpack_from("<Q", self.b, self.p)[0]; self.p += 8
        if v == 0:
            return None
        return self.sym.get(v, "?0x%x" % v)

    def var(self):
        s = self.ptr()
        return prop_name(s) if s else None

    def fname(self):
        at = self.p; self.p += 12
        return self.names.get(at, "None")

    def until(self, end):
        xs = []
        while True:
            if self.p >= len(self.b):
                raise DecodeError("overrun")
            if self.b[self.p] == end:
                self.p += 1
                return xs
            xs.append(self.expr())

    def expr(self):
        if self.p >= len(self.b):
            raise DecodeError("overrun")
        at = self.p
        op = self.u8()
        if op == 0x00: return ("local", self.var())
        if op == 0x01: return ("inst", self.var())
        if op == 0x02: return ("default", self.var())
        if op == 0x48: return ("local", self.var())          # LocalOutVariable：本实现按值拷入拷出，与局部变量相同
        if op == 0x6C: return ("inst", self.var())
        if op == 0x04: return ("return", self.expr())
        if op == 0x06: return ("jump", self.i32())
        if op == 0x07:
            t = self.i32(); return ("jifnot", self.expr(), t)
        if op == 0x09:
            self.p += 3; return ("nop", self.expr())
        if op == 0x0B: return ("nothing",)
        if op == 0x0C: self.i32(); return ("nothing",)
        if op == 0x0F:
            self.ptr(); lv = self.expr(); return ("let", lv, self.expr())
        if op in (0x14, 0x5F, 0x60, 0x44, 0x43):
            lv = self.expr(); return ("let", lv, self.expr())
        if op == 0x64:
            nm = self.var(); return ("letp", nm, self.expr())
        if op == 0x11:
            self.ptr(); return ("const", self.u8())
        if op in (0x12, 0x19, 0x1A):
            o = self.expr(); self.i32(); self.ptr(); inner = self.expr()
            return ("ctx", o, inner)
        if op == 0x51:                                         # InterfaceContext：只包一个表达式（对象 → 接口）
            return ("icast", self.expr())
        if op == 0x13:
            c = self.ptr(); return ("metacast", c, self.expr())
        if op == 0x2E:
            c = self.ptr(); return ("dyncast", c, self.expr())
        if op in (0x52, 0x54, 0x55):
            self.ptr(); return ("icast", self.expr())
        if op == 0x38:
            k = self.u8(); return ("primcast", k, self.expr())
        if op == 0x15:
            self.ptr(); return ("nothing",)
        if op == 0x17: return ("self",)
        if op == 0x18:
            self.i32(); return ("skip", self.expr())
        if op in (0x1B, 0x45):
            n = self.fname(); return ("vcall", n, self.until(0x16))
        if op in (0x1C, 0x46, 0x68):
            f = self.ptr(); return ("fcall", f, self.until(0x16))
        if op == 0x1D: return ("const", self.i32())
        if op == 0x1E:
            v = struct.unpack_from("<f", self.b, self.p)[0]; self.p += 4; return ("const", v)
        if op == 0x37:
            v = struct.unpack_from("<d", self.b, self.p)[0]; self.p += 8; return ("const", v)
        if op == 0x1F:
            e = self.b.index(0, self.p); v = self.b[self.p:e].decode("latin1"); self.p = e + 1; return ("const", v)
        if op == 0x34:
            e = self.p
            while self.b[e:e + 2] != b"\0\0": e += 2
            v = self.b[self.p:e].decode("utf-16le", "replace"); self.p = e + 2; return ("const", v)
        if op == 0x20: return ("obj", self.ptr())
        if op == 0x21: return ("name", self.fname())
        if op in (0x22, 0x23):
            v = struct.unpack_from("<3d", self.b, self.p); self.p += 24
            return ("vec", {"X": v[0], "Y": v[1], "Z": v[2]} if op == 0x23 else {"Pitch": v[0], "Yaw": v[1], "Roll": v[2]})
        if op == 0x41:
            v = struct.unpack_from("<3f", self.b, self.p); self.p += 12; return ("vec", {"X": v[0], "Y": v[1], "Z": v[2]})
        if op == 0x2B:
            self.p += 80; return ("const", None)
        if op in (0x24, 0x2C): return ("const", self.u8())
        if op == 0x25: return ("const", 0)
        if op == 0x26: return ("const", 1)
        if op == 0x27: return ("const", True)
        if op == 0x28: return ("const", False)
        if op in (0x2A, 0x2D): return ("const", None)
        if op == 0x29:
            k = self.u8()
            if k == 0 or k == 0xFF: return ("const", "")
            if k == 1:
                s = self.expr(); self.expr(); self.expr(); return ("const", s[1] if s[0] == "const" else "")
            if k in (2, 3):
                s = self.expr(); return ("const", s[1] if s[0] == "const" else "")
            if k == 4:
                self.ptr(); self.expr(); s = self.expr(); return ("const", s[1] if s[0] == "const" else "")
            raise DecodeError("text kind %d at %d" % (k, at))
        if op == 0x2F:
            st = self.ptr(); self.i32(); return ("structlit", st, self.until(0x30))
        if op == 0x31:
            lv = self.expr(); return ("setarray", lv, self.until(0x32))
        if op == 0x39:
            lv = self.expr(); self.i32(); return ("setset", lv, self.until(0x3A))
        if op == 0x3B:
            lv = self.expr(); self.i32(); return ("setmap", lv, self.until(0x3C))
        if op == 0x65:
            self.ptr(); self.i32(); return ("arraylit", self.until(0x66))
        if op == 0x3D:
            self.ptr(); self.i32(); return ("setlit", self.until(0x3E))
        if op == 0x3F:
            self.ptr(); self.ptr(); self.i32(); return ("maplit", self.until(0x40))
        if op == 0x33: return ("const", self.var())
        if op in (0x35, 0x36):
            v = struct.unpack_from("<q" if op == 0x35 else "<Q", self.b, self.p)[0]; self.p += 8; return ("const", v)
        if op == 0x42:
            m = self.var(); return ("smember", m, self.expr())
        if op == 0x4B: return ("idelegate", self.fname())
        if op == 0x61:
            n = self.fname(); lv = self.expr(); return ("bind", n, lv, self.expr())
        if op == 0x5C:
            lv = self.expr(); return ("mcadd", lv, self.expr())
        if op == 0x62:
            lv = self.expr(); return ("mcremove", lv, self.expr())
        if op == 0x5D: return ("mcclear", self.expr())
        if op == 0x63:
            sig = self.ptr(); d = self.expr(); return ("mccall", sig, d, self.until(0x16))
        if op == 0x4C: return ("push", self.i32())
        if op == 0x4D: return ("pop",)
        if op == 0x4E: return ("cjump", self.expr())
        if op == 0x4F: return ("popifnot", self.expr())
        if op == 0x53: return ("end",)
        if op == 0x5B: return ("const", self.i32())
        if op in (0x50, 0x5A, 0x5E): return ("nothing",)
        if op == 0x6A:
            k = self.u8()
            if k == 4: self.fname()
            return ("nothing",)
        if op == 0x6B:
            a = self.expr(); return ("arrref", a, self.expr())
        if op == 0x69:
            n = self.u16(); self.i32()
            idx = self.expr(); cs = []
            for _ in range(n):
                k = self.expr(); self.i32(); v = self.expr(); cs.append((k, v))
            return ("switch", idx, cs, self.expr())
        if op == 0x6D: self.ptr(); return ("const", None)
        if op == 0x67: return ("softobj", self.expr())
        raise DecodeError("unknown op 0x%02x at %d" % (op, at))


STMT = {"let", "letp", "jump", "jifnot", "push", "pop", "popifnot", "end", "cjump", "return",
        "setarray", "setset", "setmap", "mcadd", "mcremove", "mcclear", "bind", "nop", "nothing"}


def decode(hexstr, names, sym):
    """→ [(偏移, 语句)]。names: {偏移(int): 名字}；sym: {指针(int): 符号文本}"""
    d = Decoder(bytes.fromhex(hexstr), names, sym)
    out = []
    while d.p < len(d.b):
        at = d.p
        e = d.expr()
        if e[0] not in STMT:
            e = ("expr", e)
        out.append((at, e))
        if e[0] == "end":
            break
    return out
