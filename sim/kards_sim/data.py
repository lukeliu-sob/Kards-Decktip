"""读 --dump-sim-data 的导出（app_cpp/live/sim_data.json，格式见 docs/DATA_FORMATS.md 第 3 节）。"""
import json

from . import decode as dec

CPF_PARM, CPF_OUT, CPF_RET, CPF_CONST = 0x80, 0x100, 0x400, 0x2


def obj_class_name(sym):
    """'BlueprintGeneratedClass /Game/x/card_a.card_a_C' → 'card_a_C'；'Class /Script/Kards.BaseCardObject' → 'BaseCardObject'"""
    full = sym.split(" ", 1)[1] if " " in sym else sym
    return full.rsplit(".", 1)[-1]


class Prop:
    __slots__ = ("name", "type", "offset", "size", "flags", "x70", "x78")

    def __init__(self, d):
        self.name = d["name"]; self.type = d["type"]; self.offset = d.get("offset", 0); self.size = d.get("size", 0)
        self.flags = int(d.get("flags", "0") or "0", 16)
        self.x70 = d.get("x70"); self.x78 = d.get("x78")

    def inner(self):
        """数组 / 集合的元素属性、映射的 (键, 值)"""
        a = Prop(self.x70) if isinstance(self.x70, dict) else None
        b = Prop(self.x78) if isinstance(self.x78, dict) else None
        if self.type == "MapProperty":
            return a, b
        return b or a

    def struct_name(self):
        return self.x70.split(" ", 1)[1] if isinstance(self.x70, str) and " " in self.x70 else None

    def __repr__(self):
        return "Prop(%s %s)" % (self.type, self.name)


class Func:
    def __init__(self, owner, name, d, sym):
        self.owner, self.name = owner, name
        self.flags = int(d.get("flags") or "0", 16)
        self.props = [Prop(p) for p in d.get("props", [])]
        self.params = [p for p in self.props if p.flags & CPF_PARM and not p.flags & CPF_RET]
        self.ret = next((p.name for p in self.props if p.flags & CPF_RET), None)
        self._hex, self._names, self._sym = d.get("hex", ""), d.get("names", {}), sym
        self._code = None

    @property
    def code(self):
        """→ (语句列表, {偏移: 下标})"""
        if self._code is None:
            st = dec.decode(self._hex, {int(k): v for k, v in self._names.items()}, self._sym) if self._hex else []
            self._code = (st, {off: i for i, (off, _) in enumerate(st)})
        return self._code

    def __repr__(self):
        return "Func(%s.%s)" % (self.owner, self.name)


class ClassInfo:
    def __init__(self, name, d, native, sym):
        self.name, self.native = name, native
        self.super_name = d.get("super") or None
        self.props = [Prop(p) for p in d.get("props", [])]
        self.defaults = d.get("defaults", {})
        self.funcs = {fn: Func(name, fn, f, sym) for fn, f in d.get("funcs", {}).items()}
        self.super = None
        self._prop_index = None
        self._anc = None             # 继承链上全部类名（isa 用；super 连好后第一次查询时建）

    def chain(self):
        c = self
        while c:
            yield c
            c = c.super

    def isa(self, name):
        anc = self._anc
        if anc is None:
            anc = self._anc = frozenset(c.name for c in self.chain())
        return name in anc

    def find_prop(self, name):
        if self._prop_index is None:
            self._prop_index = {}
            for c in reversed(list(self.chain())):
                for p in c.props:
                    self._prop_index[p.name] = p
        return self._prop_index.get(name)

    def __repr__(self):
        return "Class(%s)" % self.name


class Program:
    def __init__(self, path):
        with open(path, encoding="utf-8") as fp:
            d = json.load(fp)
        self.sym = {int(k, 16): v for k, v in d["sym"].items()}
        self.classes = {}
        for nm, c in d.get("native_classes", {}).items():
            self.classes[nm] = ClassInfo(nm, {k: v for k, v in c.items() if k != "funcs"}, True, self.sym)   # 原生函数只进 native_sigs
        for nm, c in d["classes"].items():
            self.classes[nm] = ClassInfo(nm, c, False, self.sym)
        for c in self.classes.values():
            c.super = self.classes.get(c.super_name) if c.super_name else None
        self.native_sigs = {}
        for full, f in d.get("natives", {}).items():
            owner, _, fn = full.rpartition(".")
            owner = owner.rsplit("/", 1)[-1]
            self.native_sigs["%s.%s" % (owner, fn)] = Func(owner, fn, f, self.sym)
        # 枚举：名字 → {值: 项名}（--dump-sim-data 的 enums；位标志枚举的值可能很大，所以不用列表）
        self.enums = {nm: {val: it for it, val in items} for nm, items in d.get("enums", {}).items()}
        # 会话里服务器下发的卡池数据（导出时登录状态下的 BP_KardsSession_C；研究记录 header 里另有对局当时的一份）
        self.session = d.get("session")
        self.server_config = d.get("server_config")     # 服务器配置（ConfigSubsystem 的 JSON，同上两处都有）
        # 原生类自己的函数（BlueprintNativeEvent 等）：签名并入 native_sigs，键 "类.函数"
        for cn, c in d.get("native_classes", {}).items():
            for fn, f in (c.get("funcs") or {}).items():
                self.native_sigs.setdefault("%s.%s" % (cn, fn), Func(cn, fn, f, self.sym))
        self.structs = {}
        for full, s in d.get("structs", {}).items():
            self.structs[full] = [Prop(p) for p in s["props"]]
            self.structs.setdefault(full.rsplit(".", 1)[-1], self.structs[full])

    def func(self, owner, name):
        c = self.classes.get(owner)
        if c and name in c.funcs:
            return c.funcs[name]
        return None
