"""Kismet 字节码解释器：对象模型、调用约定（输出参数按值拷入拷出）、事件图持久帧、延迟节点排队。"""
import sys
from copy import deepcopy as _deepcopy

from .data import CPF_OUT, CPF_CONST, obj_class_name

CPF_REF = 0x08000000


def by_ref(pp):
    """按引用传的参数：输出参数，或 const 引用（UE 里 FRandomStream 这类 const& 仍会被原生函数就地修改）"""
    return bool(pp.flags & CPF_REF) or (pp.flags & CPF_OUT and not pp.flags & CPF_CONST)

sys.setrecursionlimit(20000)


class VMError(Exception):
    pass


class NativeMissing(VMError):
    pass


class UObj:
    """虚拟机里的对象：props 是属性名 → 值；uber 是各类事件图（ExecuteUbergraph_*）的持久帧"""
    __slots__ = ("cls", "props", "uber", "name", "__weakref__")

    def __init__(self, cls, name=""):
        self.cls, self.props, self.uber, self.name = cls, {}, {}, name or cls.name

    def isa(self, name):
        return self.cls.isa(name)

    def __deepcopy__(self, memo):
        # 比 copyreg 的通用路径快：类信息只读共用，属性与事件图帧递归拷贝
        o = UObj.__new__(UObj)
        memo[id(self)] = o
        o.cls, o.name = self.cls, self.name
        o.props = _deepcopy(self.props, memo)
        o.uber = _deepcopy(self.uber, memo)
        return o

    def __repr__(self):
        return "<%s>" % self.name


class ObjRef:
    """导出里只有名字的对象常量（资源、控件类等），按名字比较"""
    __slots__ = ("sym",)

    def __init__(self, sym):
        self.sym = sym

    def __eq__(self, o):
        return isinstance(o, ObjRef) and o.sym == self.sym

    def __hash__(self):
        return hash(self.sym)

    def __repr__(self):
        return "ObjRef(%s)" % self.sym


class USet:
    """UE TSet 的遍历顺序：元素存在稀疏数组里，按下标遍历；删除留空位，之后加入的元素先填最近空出的位置（后进先出），
    没有空位才追加到末尾。Python 的 set 按哈希排序，遍历顺序不同（触发顺序、随机候选顺序都取 Set_ToArray）"""
    __slots__ = ("slots", "free", "index")
    _HOLE = object()

    def __init__(self, items=()):
        if isinstance(items, USet):
            self.slots, self.free, self.index = list(items.slots), list(items.free), dict(items.index)
            return
        self.slots, self.free, self.index = [], [], {}
        for x in items:
            self.add(x)

    def add(self, x):
        if x in self.index:
            return
        if self.free:
            i = self.free.pop()
            self.slots[i] = x
        else:
            i = len(self.slots)
            self.slots.append(x)
        self.index[x] = i

    def discard(self, x):
        i = self.index.pop(x, None)
        if i is not None:
            self.slots[i] = USet._HOLE
            self.free.append(i)

    def update(self, xs):
        for x in xs:
            self.add(x)

    def difference_update(self, xs):
        for x in list(xs):
            self.discard(x)

    def __contains__(self, x):
        try:
            return x in self.index
        except TypeError:
            return False

    def __iter__(self):
        h = USet._HOLE
        return (x for x in self.slots if x is not h)

    def __len__(self):
        return len(self.index)

    def __bool__(self):
        return bool(self.index)

    def __eq__(self, o):
        if isinstance(o, (USet, set, frozenset)):
            return set(self.index) == set(o)
        return NotImplemented

    __hash__ = None

    def __deepcopy__(self, memo):
        s = USet.__new__(USet)
        s.slots, s.free, s.index = list(self.slots), list(self.free), dict(self.index)
        memo[id(self)] = s
        return s

    def __repr__(self):
        return "USet(%r)" % list(self)


_CONT = (dict, list, set, USet)


def vcopy(v):
    """值语义的深拷贝：结构体（dict）、数组（list）、集合（set）递归拷贝；对象引用不拷贝。
    虚拟机内部按写时复制共享容器（见 VM 类说明），只有 Python 侧要就地改一份独立副本时才用它"""
    t = type(v)
    if t is list:
        return [vcopy(x) if type(x) in _CONT else x for x in v]
    if t is dict:
        return {k: vcopy(x) if type(x) in _CONT else x for k, x in v.items()}
    if t is USet or t is set:
        return USet(v)
    return v


class Cell:
    __slots__ = ("c", "k")

    def __init__(self, c, k):
        self.c, self.k = c, k

    def get(self):
        return self.c[self.k]

    def set(self, v):
        self.c[self.k] = v


class TempCell:
    __slots__ = ("v",)

    def __init__(self, v=None):
        self.v = v

    def get(self):
        return self.v

    def set(self, v):
        self.v = v


class Frame:
    __slots__ = ("func", "obj", "locals", "flow", "pc_off")

    def __init__(self, func, obj, locs):
        self.func, self.obj, self.locals, self.flow = func, obj, locs, []


class VM:
    """值语义按写时复制实现：赋值、传参、返回都共享容器（list / dict / set）不拷贝；容器只在被写时复制——
    lv 写数组元素 / 结构体成员时把沿途的父容器换成浅拷贝（_cow），原生函数按引用收到的结构体先浅拷贝一份。
    约定：容器一旦存进变量 / 属性就不能被就地修改（原生函数要改就建新容器写回参数，Python 侧整体赋值）。"""

    def __init__(self, prog, natives):
        self.prog, self.natives = prog, natives
        self.cdos = {}
        self.latent = []                 # [(对象, 函数名, Linkage)]
        self.missing = {}                # 没实现的原生函数 → 调用次数
        self.strict = True               # 没实现的原生函数抛错（False = 记下后返回默认值）
        self.trace = None                # 回调 (事件, 详情)
        self.steps = 0
        self.step_limit = None           # 步数上限（死循环保护）：steps 超过它就抛 VMError
        self.world = []                  # 全部对象（GetAllActorsOfClass 等用）
        self.refs = {}                   # 世界里的单例：gamestate / logic / matchcontroller（GetGameState 等用）
        self._actors = {}                # 类名 → [已扫描到的 world 长度, 该类（含子类）对象列表]；world 只追加
        self.fast = {}                   # 蓝图 Func → 原生快速实现（fast.py；纯查询热点函数）
        self._objc = {}                  # 对象常量符号 → 解析结果（resolve_obj 缓存）
        self._fcall = {}                 # 静态调用符号 → 蓝图 Func 或原生键（eval fcall 缓存）
        from . import fast
        fast.install(self)

    def actors_of(self, name):
        """world 里属于 name 类（含子类）的对象，按加入顺序（GetAllActorsOfClass 等用；增量索引）"""
        ent = self._actors.get(name)
        if ent is None:
            ent = self._actors[name] = [0, []]
        w = self.world
        if ent[0] < len(w):
            ent[1].extend(x for x in w[ent[0]:] if x.cls.isa(name))
            ent[0] = len(w)
        return ent[1]

    # ------------------------------------------------------------ 值与对象
    def default_of(self, p, depth=0):
        t = p.type
        if t in ("IntProperty", "Int64Property", "ByteProperty", "EnumProperty", "UInt32Property", "Int16Property", "UInt64Property"):
            return 0
        if t in ("FloatProperty", "DoubleProperty"):
            return 0.0
        if t == "BoolProperty":
            return False
        if t == "NameProperty":
            return "None"
        if t in ("StrProperty", "TextProperty"):
            return ""
        if t == "StructProperty":
            return self.struct_default(p.struct_name(), depth)
        if t in ("ArrayProperty", "MulticastInlineDelegateProperty", "MulticastSparseDelegateProperty"):
            return []
        if t == "MapProperty":
            return {}
        if t == "SetProperty":
            return USet()
        return None

    def prop_zero(self, name):
        """属性名 → 该类型的零值（按名字在全部类里找第一个同名属性；“Accessed None” 时用）"""
        idx = self.prog.__dict__.get("_prop_by_name")
        if idx is None:
            idx = {}
            for c in self.prog.classes.values():
                for p in c.props:
                    idx.setdefault(p.name, p)
            self.prog._prop_by_name = idx
        p = idx.get(name)
        return self.default_of(p) if p is not None else None

    def struct_default(self, sname, depth=0):
        fields = self.prog.structs.get(sname) if sname else None
        if fields is None and sname:
            fields = self.prog.structs.get(sname.rsplit(".", 1)[-1])
        if not fields or depth > 8:
            return {}
        return {f.name: self.default_of(f, depth + 1) for f in fields}

    def convert(self, v, p):
        """导出的 JSON 默认值 → 虚拟机的值（按属性类型）"""
        if v is None:
            return self.default_of(p)
        t = p.type
        if t in ("ObjectProperty", "ClassProperty", "WeakObjectProperty", "InterfaceProperty", "SoftObjectProperty", "SoftClassProperty"):
            return self.resolve_obj(v) if isinstance(v, str) else None
        if t == "StructProperty" and isinstance(v, dict):
            fields = self.prog.structs.get(p.struct_name() or "", [])
            out = self.struct_default(p.struct_name())
            byname = {f.name: f for f in fields}
            for k, x in v.items():
                out[k] = self.convert(x, byname[k]) if k in byname else x
            return out
        if t == "ArrayProperty" and isinstance(v, list):
            inner = p.inner()
            return [self.convert(x, inner) if inner else x for x in v]
        if t == "MapProperty" and isinstance(v, list):          # 导出格式 [[键, 值], …]
            kp, vp = p.inner()
            out = {}
            for kv in v:
                if isinstance(kv, list) and len(kv) == 2:
                    k = self.convert(kv[0], kp) if kp else kv[0]
                    try:
                        out[k] = self.convert(kv[1], vp) if vp else kv[1]
                    except TypeError:                           # 不可哈希的键（结构体）：跳过
                        pass
            return out
        if t == "SetProperty" and isinstance(v, list):
            try:
                return USet(v)
            except TypeError:
                return USet()
        return v

    def resolve_obj(self, sym):
        """对象常量：类 → ClassInfo；Default__X → X 的类默认对象；其余 → ObjRef（按符号缓存）"""
        if sym is None:
            return None
        hit = self._objc.get(sym)
        if hit is None:
            hit = self._objc[sym] = self._resolve_obj(sym)
        return hit

    def _resolve_obj(self, sym):
        kind = sym.split(" ", 1)[0]
        nm = obj_class_name(sym)
        if kind in ("Class", "BlueprintGeneratedClass", "WidgetBlueprintGeneratedClass") and nm in self.prog.classes:
            return self.prog.classes[nm]
        if nm.startswith("Default__"):
            cn = nm[len("Default__"):]
            if cn in self.prog.classes:
                return self.cdo(cn)
        return ObjRef(sym)

    def cdo(self, cname):
        if cname not in self.cdos:
            self.cdos[cname] = self.new(cname, register=False, name="Default__" + cname)
        return self.cdos[cname]

    def new(self, cname, register=True, name=""):
        cls = self.prog.classes[cname] if isinstance(cname, str) else cname
        o = UObj(cls, name)
        chain = list(cls.chain())[::-1]
        for c in chain:
            for p in c.props:
                o.props[p.name] = self.default_of(p)
        for c in chain:
            for k, v in c.defaults.items():
                p = cls.find_prop(k)
                o.props[k] = self.convert(v, p) if p else v
        if register:
            self.world.append(o)
        return o

    # ------------------------------------------------------------ 查函数
    def find_func(self, obj_cls, name):
        """虚函数：沿继承链找蓝图函数，再找原生函数（签名 + 实现）"""
        for c in obj_cls.chain():
            f = c.funcs.get(name)
            if f is not None:
                return f
            key = "%s.%s" % (c.name, name)
            if key in self.natives.table:
                return key
            sig = self.prog.native_sigs.get(key)
            if sig is not None:
                # FUNC_Native（0x400）才有原生实现；纯蓝图事件（BlueprintImplementableEvent）没覆盖时 UE 什么也不做
                return key if sig.flags & 0x400 else None
        return None

    # ------------------------------------------------------------ 调用
    def call(self, obj, name, *args, **kw):
        """从外部调用：按位置给输入参数；返回 (返回值, {输出参数名: 值})"""
        f = self.find_func(obj.cls, name) if isinstance(name, str) else name
        if f is None:
            raise VMError("no function %s on %s" % (name, obj.cls.name))
        if isinstance(f, str):
            sig = self.prog.native_sigs.get(f)
            ps = sig.params if sig else []
            p = {pp.name: (args[i] if i < len(args) else self.default_of(pp)) for i, pp in enumerate(ps)}
            p.update(kw)
            r = self.natives.call(self, f, obj, p, sig)
            return r, p
        vals, i = {}, 0
        for pp in f.params:
            if pp.flags & CPF_OUT and not pp.flags & CPF_CONST and not pp.flags & CPF_REF and pp.name not in kw:
                continue                     # 纯输出参数；按引用传的输入（OutParm | ReferenceParm）照常按位置给
            if pp.name in kw:
                vals[pp.name] = kw[pp.name]
            elif i < len(args):
                vals[pp.name] = args[i]; i += 1
        return self.run_bp(f, obj, vals)

    def uber_frame(self, obj, owner):
        """对象在某个类上的事件图持久帧（第一次用到时按事件图函数的局部变量填默认值）"""
        locs = obj.uber.get(owner)
        if locs is None:
            cls = self.prog.classes.get(owner)
            f = cls.funcs.get("ExecuteUbergraph_" + owner[:-2] if owner.endswith("_C") else owner) if cls else None
            if f is None and cls is not None:
                f = next((g for n, g in cls.funcs.items() if n.startswith("ExecuteUbergraph_")), None)
            locs = obj.uber[owner] = {p.name: self.default_of(p) for p in f.props} if f else {}
        return locs

    def run_bp(self, f, obj, vals):
        if self.trace:
            self.trace("bp", (f.owner, f.name))
        fast = self.fast.get(f)
        if fast is not None:
            return fast(self, obj, vals)
        if f.name.startswith("ExecuteUbergraph_"):
            locs = self.uber_frame(obj, f.owner)
        else:
            locs = {p.name: self.default_of(p) for p in f.props}
        locs.update(vals)
        fr = Frame(f, obj, locs)
        self.exec_frame(fr)
        outs = {p.name: locs.get(p.name) for p in f.params if p.flags & CPF_OUT}
        return (locs.get(f.ret) if f.ret else None), outs

    def do_call(self, f, obj, argnodes, fr):
        """字节码里的调用：f 是蓝图 Func 或原生键 'Class.Func'；参数在调用方帧里求值（UE：Stack.Object）"""
        if isinstance(f, str):
            sig = self.prog.native_sigs.get(f)
            ps = sig.params if sig else []
            p, cells = {}, []
            for i, an in enumerate(argnodes):
                pp = ps[i] if i < len(ps) else None
                nm = pp.name if pp else "_%d" % i
                if pp is not None and by_ref(pp):
                    c = self.lv(an, fr)
                    v = c.get()
                    # 结构体（随机流等）会被原生函数就地改：浅拷贝一份；映射 / 数组的原生函数都建新容器写回，不用拷
                    p[nm] = dict(v) if type(v) is dict and pp.type == "StructProperty" else v; cells.append((nm, c))
                else:
                    p[nm] = self.eval(an, fr)
            r = self.natives.call(self, f, obj, p, sig)
            for nm, c in cells:
                c.set(p[nm])
            return r
        vals, cells = {}, []
        for pp, an in zip(f.params, argnodes):
            if pp.flags & CPF_OUT and not pp.flags & CPF_CONST:
                c = self.lv(an, fr)
                vals[pp.name] = c.get(); cells.append((pp.name, c))
            else:
                vals[pp.name] = self.eval(an, fr)
        if obj is None:
            return None
        ret, outs = self.run_bp(f, obj, vals)
        for nm, c in cells:
            c.set(outs.get(nm))
        return ret

    # ------------------------------------------------------------ 执行
    def exec_frame(self, fr):
        try:
            self._exec(fr)
        except Exception as ex:            # 给异常补上字节码调用链（类.函数+偏移），定位用
            loc = getattr(ex, "kloc", None)
            if loc is None:
                loc = []
                try:
                    ex.kloc = loc
                except AttributeError:
                    raise
            loc.append("%s.%s+%s" % (fr.func.owner, fr.func.name, getattr(fr, "pc_off", "?")))
            raise

    def _exec(self, fr):
        st, index = fr.func.code
        pc, n = 0, len(st)
        while pc < n:
            self.steps += 1
            if self.step_limit is not None and self.steps > self.step_limit:
                raise VMError("step limit exceeded")
            off, s = st[pc]
            fr.pc_off = off
            pc += 1
            k = s[0]
            if k == "let":
                v = self.eval(s[2], fr)
                self.lv(s[1], fr).set(v)
            elif k == "expr":
                self.eval(s[1], fr)
            elif k == "jifnot":
                if not self.eval(s[1], fr):
                    pc = index[s[2]]
            elif k == "jump":
                pc = index[s[1]]
            elif k == "push":
                fr.flow.append(s[1])
            elif k == "pop":
                if not fr.flow:
                    return
                pc = index[fr.flow.pop()]
            elif k == "popifnot":
                if not self.eval(s[1], fr):
                    if not fr.flow:
                        return
                    pc = index[fr.flow.pop()]
            elif k == "cjump":
                pc = index[self.eval(s[1], fr)]
            elif k in ("return", "end"):
                return
            elif k == "letp":
                self.uber_frame(fr.obj, fr.func.owner)[s[1]] = self.eval(s[2], fr)
            elif k == "setarray":
                self.lv(s[1], fr).set([self.eval(x, fr) for x in s[2]])
            elif k == "setset":
                self.lv(s[1], fr).set(USet(self.eval(x, fr) for x in s[2]))
            elif k == "setmap":
                xs = [self.eval(x, fr) for x in s[2]]
                self.lv(s[1], fr).set({xs[i]: xs[i + 1] for i in range(0, len(xs), 2)})
            elif k == "mcadd":
                c = self.lv(s[1], fr); lst = list(c.get() or []); d = self.eval(s[2], fr)
                if d not in lst:
                    lst.append(d)
                c.set(lst)
            elif k == "mcremove":
                c = self.lv(s[1], fr); d = self.eval(s[2], fr)
                c.set([x for x in (c.get() or []) if x != d])
            elif k == "mcclear":
                self.lv(s[1], fr).set([])
            elif k == "bind":
                self.lv(s[2], fr).set(("delegate", self.eval(s[3], fr), s[1]))
            elif k in ("nop", "nothing"):
                pass
            else:
                raise VMError("stmt %s at %s.%s+%d" % (k, fr.func.owner, fr.func.name, off))

    def lv(self, e, fr, ctx=None):
        k = e[0]
        if k == "local":
            return Cell(fr.locals, e[1])
        if k in ("inst", "default"):
            o = ctx if ctx is not None else fr.obj
            if o is None:
                return TempCell()
            return Cell(o.props, e[1])
        if k == "ctx":
            o = self.eval(e[1], fr, ctx)
            if not isinstance(o, UObj):
                return TempCell()
            return self.lv(e[2], fr, o)
        if k == "smember":                   # 写结构体成员：父结构体写时复制
            pc = self.lv(e[2], fr, ctx)
            parent = pc.get()
            if not isinstance(parent, dict):
                return TempCell()
            parent = dict(parent); pc.set(parent)
            return Cell(parent, e[1])
        if k == "arrref":                    # 写数组元素：数组写时复制
            pc = self.lv(e[1], fr, ctx)
            a = pc.get(); i = self.eval(e[2], fr)
            if not isinstance(a, list) or not 0 <= i < len(a):
                return TempCell()
            a = list(a); pc.set(a)
            return Cell(a, i)
        if k == "skip":
            return self.lv(e[1], fr, ctx)
        return TempCell(self.eval(e, fr, ctx))

    def eval(self, e, fr, ctx=None):
        k = e[0]
        if k == "local":
            return fr.locals.get(e[1])
        if k in ("inst", "default"):
            o = ctx if ctx is not None else fr.obj
            return o.props.get(e[1]) if isinstance(o, UObj) else None
        if k == "const" or k == "name":
            return e[1]
        if k == "fcall":
            sym = e[1] or ""
            f = self._fcall.get(sym)
            if f is None:
                owner, _, name = sym.split(" ", 1)[-1].rpartition(".")
                owner = owner.rsplit(".", 1)[-1].rsplit("/", 1)[-1]
                cls = self.prog.classes.get(owner)
                f = cls.funcs.get(name) if cls is not None and not cls.native else None
                if f is None:
                    f = "%s.%s" % (owner, name)
                self._fcall[sym] = f
            target = ctx if ctx is not None else fr.obj
            return self.do_call(f, target, e[2], fr)
        if k == "vcall":
            target = ctx if ctx is not None else fr.obj
            if not isinstance(target, UObj):
                return None
            f = self.find_func(target.cls, e[1])
            if f is None:
                if self.trace:
                    self.trace("novirt", (target.cls.name, e[1]))
                return None              # 接口函数在没实现的对象上调用：什么也不做
            return self.do_call(f, target, e[2], fr)
        if k == "ctx":
            o = self.eval(e[1], fr, ctx)
            if o is None:
                if self.trace:               # UE 的 “Accessed None”：上下文为空，调用 / 取值跳过
                    self.trace("nullctx", (fr.func.owner, fr.func.name, e[2][0], e[2][1] if len(e[2]) > 1 else None))
                if e[2][0] in ("inst", "default"):
                    return self.prop_zero(e[2][1])   # 读空对象的属性：UE 给该属性类型的零值（CardID → 0），不是空
                return None
            return self.eval(e[2], fr, o)
        if k == "self":
            return fr.obj
        if k == "obj":
            return self.resolve_obj(e[1])
        if k == "dyncast":
            v = self.eval(e[2], fr, ctx)
            cn = obj_class_name(e[1]) if e[1] else None
            if isinstance(v, UObj):
                return v if cn is None or v.isa(cn) else None
            if hasattr(v, "chain"):       # 类引用
                return v
            return None
        if k in ("metacast", "icast", "skip", "softobj"):
            return self.eval(e[-1], fr, ctx)
        if k == "primcast":
            v = self.eval(e[2], fr, ctx)
            if e[1] in (0x47, 0x49):
                return v is not None and v is not False
            return v
        if k == "smember":
            s = self.eval(e[2], fr, ctx)
            return s.get(e[1]) if isinstance(s, dict) else None
        if k == "arrref":
            a = self.eval(e[1], fr, ctx); i = self.eval(e[2], fr)
            return a[i] if isinstance(a, list) and 0 <= i < len(a) else None
        if k == "structlit":
            sname = e[1].split(" ", 1)[-1] if e[1] else None
            fields = self.prog.structs.get(sname) or self.prog.structs.get((sname or "").rsplit(".", 1)[-1]) or []
            vals = [self.eval(x, fr) for x in e[2]]
            if len(fields) == len(vals):
                return {f.name: v for f, v in zip(fields, vals)}
            return {"_%d" % i: v for i, v in enumerate(vals)}
        if k == "vec":
            return dict(e[1])
        if k == "arraylit":
            return [self.eval(x, fr) for x in e[1]]
        if k == "setlit":
            return USet(self.eval(x, fr) for x in e[1])
        if k == "maplit":
            xs = [self.eval(x, fr) for x in e[1]]
            return {xs[i]: xs[i + 1] for i in range(0, len(xs), 2)}
        if k == "switch":
            v = self.eval(e[1], fr)
            for key, val in e[2]:
                if self.eval(key, fr) == v:
                    return self.eval(val, fr)
            return self.eval(e[3], fr)
        if k == "idelegate":
            return ("delegate", fr.obj, e[1])
        if k == "mccall":
            ds = self.eval(e[2], fr, ctx) or []
            args = [self.eval(a, fr) for a in e[3]]
            for d in list(ds):
                if isinstance(d, tuple) and d[0] == "delegate" and isinstance(d[1], UObj):
                    self.call(d[1], d[2], *args)
            return None
        if k == "nothing":
            return None
        if k == "return":
            return self.eval(e[1], fr, ctx)
        raise VMError("expr %s in %s.%s" % (k, fr.func.owner, fr.func.name))

    # ------------------------------------------------------------ 延迟节点
    def run_latent(self, limit=10000):
        """把排队的延迟节点（Delay 等）依次续上；返回执行了几个"""
        n = 0
        while self.latent and n < limit:
            obj, fn, linkage = self.latent.pop(0)
            f = self.find_func(obj.cls, fn)
            if f is not None and not isinstance(f, str):
                self.run_bp(f, obj, {"EntryPoint": linkage})
            n += 1
        return n
