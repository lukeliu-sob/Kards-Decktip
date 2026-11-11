"""UE5 蓝图（Kismet）字节码：反汇编成表达式树 + 针对“候选池循环”的解释器。

输入是 KardsReplica.exe --dump-card-data 导出的 JSON（内存里的字节码：对象 / 属性引用都是 8 字节指针，
FName 常量是 12 字节 FScriptName，名字由导出时按偏移解析好）。只实现卡牌蓝图里用得到的操作码；
遇到不认识的操作码抛 KismetError（调用方跳过该函数）。
"""
import struct


class KismetError(Exception):
    pass


# ---------------------------------------------------------------- 表达式树
# 节点都是 tuple，第一个元素是种类：
#   ("var", 名字)               局部 / 成员 / 输出变量
#   ("const", 值)                int / float / bool / str / None
#   ("name", 名字)               FName 常量
#   ("obj", 符号)                对象常量
#   ("call", 函数名, 上下文, [参数])   上下文 None = 静态 / self
#   ("member", 对象表达式, 属性名)
#   ("struct", 结构体, [字段])
#   ("array", [元素])
#   ("switch", 索引, [(键, 值)], 默认)
#   ("cast", 表达式)
#   ("other", 文本)
# 语句：("let", 目标, 值) ("jump", 目标偏移) ("jifnot", 条件, 目标) ("push", 偏移) ("pop",)
#       ("popifnot", 条件) ("return",) ("end",) ("expr", 表达式) ("cjump", 表达式)


def short(sym):
    """符号表文本 → 短名：'[IntProperty] Foo' → 'Foo'；'Function KismetMathLibrary.Less_IntInt' → 'Less_IntInt'"""
    if sym.startswith("["):
        return sym.split("] ", 1)[1]
    parts = sym.split(" ", 1)
    nm = parts[1] if len(parts) > 1 else parts[0]
    return nm.rsplit(".", 1)[-1]


class Decoder:
    def __init__(self, b, names, sym):
        self.b, self.names, self.sym, self.p = b, names, sym, 0

    def u8(self):
        v = self.b[self.p]; self.p += 1; return v

    def i32(self):
        v = struct.unpack_from("<i", self.b, self.p)[0]; self.p += 4; return v

    def ptr(self):
        v = struct.unpack_from("<Q", self.b, self.p)[0]; self.p += 8
        s = self.sym.get(v)
        return short(s) if s else "0x%x" % v

    def ptr_full(self):
        v = struct.unpack_from("<Q", self.b, self.p)[0]; self.p += 8
        return self.sym.get(v, "0x%x" % v)

    def fname(self):
        at = self.p; self.p += 12
        return self.names.get(at, "?name")

    def args(self):
        out = []
        while True:
            if self.p >= len(self.b):
                raise KismetError("args overrun")
            if self.b[self.p] == 0x16:
                self.p += 1
                return out
            out.append(self.expr())

    def expr(self):
        if self.p >= len(self.b):
            raise KismetError("overrun")
        op = self.u8(); at = self.p - 1
        if op in (0x00, 0x01, 0x02, 0x48, 0x6C):
            return ("var", self.ptr())
        if op == 0x04:
            return ("ret", self.expr())
        if op == 0x06:
            return ("jump", self.i32())
        if op == 0x07:
            t = self.i32(); return ("jifnot", self.expr(), t)
        if op == 0x09:
            self.p += 3; return ("other", "assert:" + str(self.expr()))
        if op in (0x0B, 0x0C):
            if op == 0x0C: self.i32()
            return ("const", None)
        if op == 0x0F:
            self.ptr(); a = self.expr(); return ("let", a, self.expr())
        if op in (0x14, 0x5F, 0x60, 0x44, 0x43, 0x64):
            if op == 0x64: self.ptr(); return ("let", ("other", "persistent"), self.expr())
            a = self.expr(); return ("let", a, self.expr())
        if op in (0x12, 0x19, 0x1A, 0x51):
            o = self.expr(); self.i32(); self.ptr(); e = self.expr()
            if e[0] == "call":
                return ("call", e[1], o, e[3])
            if e[0] == "var":
                return ("member", o, e[1])
            return ("ctx", o, e)
        if op in (0x13, 0x2E, 0x52, 0x54, 0x55):
            self.ptr(); return ("cast", self.expr())
        if op == 0x38:
            self.u8(); return ("cast", self.expr())
        if op == 0x15:
            self.ptr(); return ("other", "endparm")
        if op == 0x16:
            return ("other", ")")
        if op == 0x17:
            return ("var", "self")
        if op == 0x18:
            self.i32(); return self.expr()
        if op in (0x1B, 0x45):
            n = self.fname(); return ("call", n, None, self.args())
        if op in (0x1C, 0x46, 0x68):
            f = self.ptr(); return ("call", f, None, self.args())
        if op == 0x1D:
            return ("const", self.i32())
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
        if op == 0x20:
            return ("obj", self.ptr_full())
        if op == 0x21:
            return ("name", self.fname())
        if op == 0x22 or op == 0x23 or op == 0x41:
            n = {0x22: 24, 0x23: 24, 0x41: 12}[op]; self.p += n; return ("const", None)
        if op == 0x2B:
            self.p += 80; return ("const", None)
        if op == 0x24 or op == 0x2C:
            return ("const", self.u8())
        if op == 0x25:
            return ("const", 0)
        if op == 0x26:
            return ("const", 1)
        if op == 0x27:
            return ("const", True)
        if op == 0x28:
            return ("const", False)
        if op in (0x2A, 0x2D):
            return ("const", None)
        if op == 0x29:
            k = self.u8()
            if k == 0: return ("const", "")
            if k == 1: self.expr(); self.expr(); return ("const", self.expr()[1] if True else "")
            if k in (2, 4): return ("const", self.expr()[1])
            if k == 3: self.ptr(); self.expr(); return ("const", "")
            if k == 0xFF: return ("const", "")
            raise KismetError("text kind %d at %d" % (k, at))
        if op == 0x2F:
            st = self.ptr(); self.i32(); xs = []
            while self.b[self.p] != 0x30: xs.append(self.expr())
            self.p += 1; return ("struct", st, xs)
        if op in (0x31, 0x39, 0x3B):
            a = self.expr()
            if op != 0x31: self.i32()
            end = {0x31: 0x32, 0x39: 0x3A, 0x3B: 0x3C}[op]; xs = []
            while self.b[self.p] != end: xs.append(self.expr())
            self.p += 1; return ("let", a, ("array", xs))
        if op in (0x65, 0x3D, 0x3F):
            self.ptr()
            if op == 0x3F: self.ptr()
            self.i32(); end = {0x65: 0x66, 0x3D: 0x3E, 0x3F: 0x40}[op]; xs = []
            while self.b[self.p] != end: xs.append(self.expr())
            self.p += 1; return ("array", xs)
        if op == 0x42:
            pr = self.ptr(); return ("member", self.expr(), pr)
        if op == 0x4B:
            return ("other", "delegate:" + self.fname())
        if op == 0x61:
            n = self.fname(); self.expr(); self.expr(); return ("other", "bind:" + n)
        if op in (0x5C, 0x62):
            self.expr(); self.expr(); return ("other", "mcdelegate")
        if op == 0x5D:
            self.expr(); return ("other", "mcclear")
        if op == 0x63:
            self.ptr(); self.expr(); self.args(); return ("other", "mccall")
        if op == 0x4C:
            return ("push", self.i32())
        if op == 0x4D:
            return ("pop",)
        if op == 0x4E:
            return ("cjump", self.expr())
        if op == 0x4F:
            return ("popifnot", self.expr())
        if op == 0x53:
            return ("end",)
        if op == 0x5B:
            return ("const", self.i32())
        if op in (0x5A, 0x5E, 0x50, 0x6A):
            if op == 0x6A:
                k = self.u8()
                if k == 4: self.fname()
            return ("other", "trace")
        if op == 0x6B:
            a = self.expr(); b = self.expr(); return ("index", a, b)
        if op == 0x69:
            n = struct.unpack_from("<H", self.b, self.p)[0]; self.p += 2; self.i32()
            idx = self.expr(); cs = []
            for _ in range(n):
                k = self.expr(); self.i32(); v = self.expr(); cs.append((k, v))
            return ("switch", idx, cs, self.expr())
        if op == 0x33:
            return ("other", "prop:" + self.ptr())
        if op == 0x6D:
            return ("other", "field:" + self.ptr())
        if op == 0x11:
            pr = self.ptr(); return ("const", self.u8())
        if op in (0x35, 0x36):
            v = struct.unpack_from("<q", self.b, self.p)[0]; self.p += 8; return ("const", v)
        if op == 0x67:
            return ("other", "softobj:" + str(self.expr()))
        raise KismetError("unknown op 0x%02x at %d" % (op, at))


def decode(hexstr, names, sym):
    """→ [(偏移, 语句)]。names: {偏移(int): 名字}；sym: {指针(int): 符号文本}"""
    d = Decoder(bytes.fromhex(hexstr), names, sym)
    out = []
    while d.p < len(d.b):
        at = d.p
        e = d.expr()
        if e[0] == "ret":
            e = ("return",)
        elif e[0] not in ("let", "jump", "jifnot", "push", "pop", "popifnot", "end", "cjump"):
            e = ("expr", e)
        out.append((at, e))
        if e[0] == "end":
            break
    return out


def fmt(e):
    """调试用：表达式树 → 文本"""
    k = e[0]
    if k == "var": return e[1]
    if k == "const": return repr(e[1])
    if k == "name": return "'%s'" % e[1]
    if k == "obj": return "obj(%s)" % e[1]
    if k == "call": return "%s%s(%s)" % (fmt(e[2]) + "." if e[2] else "", e[1], ", ".join(fmt(x) for x in e[3]))
    if k == "member": return "%s.%s" % (fmt(e[1]), e[2])
    if k == "struct": return "%s{%s}" % (e[1], ", ".join(fmt(x) for x in e[2]))
    if k == "array": return "[%s]" % ", ".join(fmt(x) for x in e[1])
    if k == "let": return "%s = %s" % (fmt(e[1]), fmt(e[2]))
    if k == "jifnot": return "if not %s jump %d" % (fmt(e[1]), e[2])
    if k == "popifnot": return "pop_if_not %s" % fmt(e[1])
    if k == "expr": return fmt(e[1])
    if k == "switch": return "switch(%s)" % fmt(e[1])
    if k in ("jump", "push"): return "%s %d" % (k, e[1])
    if k == "cast": return "cast(%s)" % fmt(e[1])
    return str(e)
