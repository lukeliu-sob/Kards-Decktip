"""原生函数表：UE 通用库（数学 / 数组 / 字符串 / 映射 / 系统）+ 游戏原生函数。

实现签名 fn(vm, obj, p)：p 是 {参数名: 值}（输入参数已求值，输出参数是当前值），把输出写回 p，返回值用 return。
参数名以导出的原生函数签名为准；签名里没有的函数（导出时没被引用到）按位置名 _0、_1 …
界面 / 动画 / 网络类调用登记成空函数（NOOP），模拟器里不需要它们的效果。
"""
import math
import re

from .rng import to_i32, RandomStream
from .vm import NativeMissing, UObj, USet, vcopy


def _args(p):
    return list(p.values())


def _ret(p, v):
    if "ReturnValue" in p:
        p["ReturnValue"] = v
    return v


def _i32(v):
    return to_i32(int(v))


def _idiv(a, b):
    if b == 0:
        return 0
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def _imod(a, b):
    if b == 0:
        return 0
    return a - b * _idiv(a, b)


class Natives:
    def __init__(self):
        self.table = {}
        self.noop = set()
        self.by_name = {}
        self.lower = {}
        self.cache = {}              # 键 → (实现, 函数名)；表在 import 时注册完，之后只读

    def reg(self, *keys):
        def deco(fn):
            for k in keys:
                self.table[k] = fn
                self.lower[k.lower()] = fn
                self.by_name.setdefault(k.rsplit(".", 1)[-1], fn)
                self.by_name.setdefault(k.rsplit(".", 1)[-1].lower(), fn)
            return fn
        return deco

    def resolve(self, key):
        fn = self.table.get(key) or self.lower.get(key.lower())     # FName 不区分大小写（字节码里有 max / Max 两种写法）
        name = key.rsplit(".", 1)[-1]
        if fn is None:
            fn = self.by_name.get(name) or self.by_name.get(name.lower())
        if fn is None:
            fn = generic(name)
        return fn, name

    def call(self, vm, key, obj, p, sig):
        hit = self.cache.get(key)
        if hit is None:
            hit = self.cache[key] = self.resolve(key)
        fn, name = hit
        if fn is None:
            if key in self.noop or name in self.noop or _is_noop(key):
                return None
            vm.missing[key] = vm.missing.get(key, 0) + 1
            if vm.strict:
                raise NativeMissing(key)
            return None
        return fn(vm, obj, p)


N = Natives()

# ---------------------------------------------------------------- 运算符：按名字规则实现（Add_IntInt、Less_DoubleDouble …）
_BIN = {
    "Add": lambda a, b: a + b, "Subtract": lambda a, b: a - b, "Multiply": lambda a, b: a * b,
    "Less": lambda a, b: a < b, "Greater": lambda a, b: a > b, "LessEqual": lambda a, b: a <= b,
    "GreaterEqual": lambda a, b: a >= b, "EqualEqual": lambda a, b: a == b, "NotEqual": lambda a, b: a != b,
    "And": lambda a, b: a & b, "Or": lambda a, b: a | b, "Xor": lambda a, b: a ^ b,
}
_INTY = ("Int", "Byte", "Int64")


def generic(name):
    m = re.match(r"^(Add|Subtract|Multiply|Divide|Percent|Less|Greater|LessEqual|GreaterEqual|EqualEqual|NotEqual|And|Or|Xor)_([A-Za-z0-9]+)$", name)
    if m:
        op, ty = m.groups()
        inty = ty.startswith(_INTY) and not ty.startswith("IntPoint")
        if op == "Divide":
            f = (lambda a, b: _idiv(a, b)) if inty else (lambda a, b: a / b if b else 0.0)
        elif op == "Percent":
            f = (lambda a, b: _imod(a, b)) if inty else (lambda a, b: math.fmod(a, b) if b else 0.0)
        elif op in ("EqualEqual", "NotEqual") and ty in ("StrStr", "NameName", "TextText") or op in ("EqualEqual", "NotEqual") and "Stri" in ty:
            ci = "Stri" in ty or ty in ("NameName",)
            base = _BIN[op]
            f = (lambda a, b: base(str(a).lower(), str(b).lower())) if ci else base
        else:
            f = _BIN[op]
        wrap = ty.startswith("Int") and not ty.startswith("Int64") and op in ("Add", "Subtract", "Multiply")
        byte = ty.startswith("Byte") and op in ("Add", "Subtract", "Multiply")

        def run(vm, obj, p, f=f, wrap=wrap, byte=byte):
            a = _args(p)
            v = f(a[0], a[1])
            if wrap:
                v = _i32(v)
            elif byte:
                v = int(v) & 0xFF
            return _ret(p, v)
        return run
    if name.startswith("Conv_"):
        return _conv(name)
    return None


def _conv(name):
    src_dst = name[5:]
    def run(vm, obj, p):
        a = _args(p)[0] if p else None
        d = src_dst
        if d.endswith("ToString") or d.endswith("ToText") or d.endswith("ToName"):
            if isinstance(a, bool):
                v = "true" if a else "false"
            elif isinstance(a, float):
                v = ("%f" % a)
            elif isinstance(a, UObj):
                v = a.name
            else:
                v = "" if a is None else str(a)
        elif d.endswith("ToInt") or d.endswith("ToInteger") or d.endswith("ToByte") or d.endswith("ToInt64"):
            v = int(a) if a is not None else 0
            if d.endswith("ToByte"):
                v &= 0xFF
            elif not d.endswith("ToInt64"):
                v = _i32(v)
        elif d.endswith("ToFloat") or d.endswith("ToDouble"):
            v = float(a or 0)
        elif d.endswith("ToBool"):
            v = bool(a)
        else:
            v = a
        return _ret(p, v)
    return run


def _is_noop(key):
    k = key.rsplit(".", 1)[-1]
    return k.startswith("Campaign") or bool(re.match(r"^(Print|Notify|Play|Spawn.*Emitter|Set(Visibility|Text|Color|Brush|Material|Actor|Render|Relative|World|Hidden)|K2_Set|Show|Hide|Update.*Visual|Log|Report|Debug|Draw)", k))


# ---------------------------------------------------------------- KismetMathLibrary
@N.reg("KismetMathLibrary.Not_PreBool")
def _not(vm, o, p): return _ret(p, not _args(p)[0])

@N.reg("KismetMathLibrary.BooleanAND")
def _band(vm, o, p): a = _args(p); return _ret(p, bool(a[0] and a[1]))

@N.reg("KismetMathLibrary.BooleanOR")
def _bor(vm, o, p): a = _args(p); return _ret(p, bool(a[0] or a[1]))

@N.reg("KismetMathLibrary.BooleanXOR")
def _bxor(vm, o, p): a = _args(p); return _ret(p, bool(a[0]) != bool(a[1]))

@N.reg("KismetMathLibrary.BooleanNAND")
def _bnand(vm, o, p): a = _args(p); return _ret(p, not (a[0] and a[1]))

@N.reg("KismetMathLibrary.Max", "KismetMathLibrary.FMax", "KismetMathLibrary.MaxInt64")
def _max(vm, o, p): a = _args(p); return _ret(p, max(a[0], a[1]))

@N.reg("KismetMathLibrary.Min", "KismetMathLibrary.FMin", "KismetMathLibrary.MinInt64")
def _min(vm, o, p): a = _args(p); return _ret(p, min(a[0], a[1]))

@N.reg("KismetMathLibrary.Clamp", "KismetMathLibrary.FClamp")
def _clamp(vm, o, p): a = _args(p); return _ret(p, max(a[1], min(a[2], a[0])))

@N.reg("KismetMathLibrary.Abs_Int", "KismetMathLibrary.Abs", "KismetMathLibrary.Abs_Int64")
def _abs(vm, o, p): return _ret(p, abs(_args(p)[0]))

@N.reg("KismetMathLibrary.SignOfInteger")
def _sgn(vm, o, p): a = _args(p)[0]; return _ret(p, (a > 0) - (a < 0))

def _mk_round(fn):
    def run(vm, o, p): return _ret(p, _i32(fn(_args(p)[0])))
    return run

N.reg("KismetMathLibrary.FTrunc")(_mk_round(math.trunc))
N.reg("KismetMathLibrary.FFloor")(_mk_round(math.floor))
N.reg("KismetMathLibrary.FCeil")(_mk_round(math.ceil))
N.reg("KismetMathLibrary.Round")(_mk_round(lambda x: math.floor(x + 0.5) if x >= 0 else -math.floor(-x + 0.5)))

@N.reg("KismetMathLibrary.SelectInt", "KismetMathLibrary.SelectFloat", "KismetMathLibrary.SelectString", "KismetMathLibrary.SelectObject",
       "KismetMathLibrary.SelectName", "KismetMathLibrary.SelectClass", "KismetMathLibrary.SelectText")
def _select(vm, o, p): a = _args(p); return _ret(p, a[0] if a[2] else a[1])

@N.reg("KismetMathLibrary.InRange_IntInt", "KismetMathLibrary.InRange_FloatFloat")
def _inrange(vm, o, p):
    v, lo, hi, il, ih = _args(p)[:5]
    return _ret(p, (v >= lo if il else v > lo) and (v <= hi if ih else v < hi))

@N.reg("KismetMathLibrary.MakeRandomStream")
def _mkstream(vm, o, p): s = _i32(_args(p)[0]); return _ret(p, {"InitialSeed": s, "Seed": s})

def _stream(d):
    r = RandomStream(d.get("InitialSeed", 0)); r.seed = d.get("Seed", 0)
    return r

def _put(d, r):
    d["Seed"] = r.seed

@N.reg("KismetMathLibrary.RandomIntegerInRangeFromStream")
def _rir(vm, o, p):
    # UE5：RandomIntegerInRangeFromStream(const FRandomStream& Stream, int32 Min, int32 Max)；Stream 是引用，种子就地推进
    st = p.get("Stream"); a = _args(p)
    if not isinstance(st, dict):
        st, lo, hi = a[0], a[1], a[2]
    else:
        lo, hi = p.get("Min", a[1]), p.get("Max", a[2])
    r = _stream(st); v = r.rand_range(lo, hi); _put(st, r)
    vm.rng_draws = getattr(vm, "rng_draws", 0) + 1
    return _ret(p, v)

@N.reg("KismetMathLibrary.RandomFloatFromStream")
def _rff(vm, o, p):
    st = _args(p)[0]; r = _stream(st); v = r.fraction(); _put(st, r); return _ret(p, v)

@N.reg("KismetMathLibrary.RandomBoolFromStream")
def _rbf(vm, o, p):
    st = _args(p)[0]; r = _stream(st); v = r.rand_range(0, 1) == 1; _put(st, r); return _ret(p, v)

@N.reg("KismetMathLibrary.RandomIntegerInRange", "KismetMathLibrary.RandomFloatInRange", "KismetMathLibrary.RandomFloat",
       "KismetMathLibrary.RandomBool", "KismetMathLibrary.RandomInteger")
def _unseeded(vm, o, p):
    # 不带随机流的随机只出现在界面 / 动画里；固定返回下限，避免引入不确定性
    a = _args(p)
    return _ret(p, a[0] if a else 0)

# ---------------------------------------------------------------- KismetArrayLibrary（数组参数按引用：输出参数拷回）
def _arr(p, name="TargetArray"):
    a = p.get(name)
    if a is None:
        a = _args(p)[0]
    return a if isinstance(a, list) else []

@N.reg("KismetArrayLibrary.Array_Length")
def _alen(vm, o, p): return _ret(p, len(_arr(p)))

@N.reg("KismetArrayLibrary.Array_LastIndex")
def _alast(vm, o, p): return _ret(p, len(_arr(p)) - 1)

@N.reg("KismetArrayLibrary.Array_IsEmpty")
def _aempty(vm, o, p): return _ret(p, len(_arr(p)) == 0)

@N.reg("KismetArrayLibrary.Array_IsNotEmpty")
def _anempty(vm, o, p): return _ret(p, len(_arr(p)) > 0)

@N.reg("KismetArrayLibrary.Array_IsValidIndex")
def _avalid(vm, o, p): a = _arr(p); i = _args(p)[1]; return _ret(p, 0 <= i < len(a))

def _zero_like(v):
    """同类型的零值（UE 越界取数组元素时 InnerProp->InitializeValue：整数 0、对象空、结构体各字段清零）"""
    t = type(v)
    if t is bool:
        return False
    if t is int:
        return 0
    if t is float:
        return 0.0
    if t is str:
        return ""
    if t is list:
        return []
    if t is USet:
        return USet()
    if t is dict:
        return {k: _zero_like(x) for k, x in v.items()}
    return None


@N.reg("KismetArrayLibrary.Array_Get")
def _aget(vm, o, p):
    # 越界：UE 打警告并把输出初始化成元素类型的零值；类型取输出变量当前的值（蓝图局部变量按声明类型初始化过）
    a = _arr(p); ks = list(p); i = p[ks[1]]
    if isinstance(i, int) and 0 <= i < len(a):
        p[ks[2]] = vcopy(a[i])
    else:
        cur = p[ks[2]]
        p[ks[2]] = _zero_like(cur if cur is not None or not a else a[0])
    return None

@N.reg("KismetArrayLibrary.Array_Set")
def _aset(vm, o, p):
    a = list(_arr(p)); ks = list(p); i, v = p[ks[1]], p[ks[2]]; grow = p[ks[3]] if len(ks) > 3 else False
    if i >= len(a) and grow:
        a.extend([None] * (i + 1 - len(a)))
    if 0 <= i < len(a):
        a[i] = vcopy(v)
    p[ks[0]] = a

@N.reg("KismetArrayLibrary.Array_Add")
def _aadd(vm, o, p):
    a = list(_arr(p)); ks = list(p); a.append(vcopy(p[ks[1]])); p[ks[0]] = a; return _ret(p, len(a) - 1)

@N.reg("KismetArrayLibrary.Array_AddUnique")
def _aaddu(vm, o, p):
    a = list(_arr(p)); ks = list(p); v = p[ks[1]]
    if v in a:
        return _ret(p, -1)
    a.append(vcopy(v)); p[ks[0]] = a; return _ret(p, len(a) - 1)

@N.reg("KismetArrayLibrary.Array_Insert")
def _ains(vm, o, p):
    a = list(_arr(p)); ks = list(p); a.insert(p[ks[2]], vcopy(p[ks[1]])); p[ks[0]] = a

@N.reg("KismetArrayLibrary.Array_Remove")
def _arem(vm, o, p):
    a = list(_arr(p)); ks = list(p); i = p[ks[1]]
    if 0 <= i < len(a):
        del a[i]
    p[ks[0]] = a

@N.reg("KismetArrayLibrary.Array_RemoveItem")
def _aremi(vm, o, p):
    a = _arr(p); ks = list(p); v = p[ks[1]]; b = [x for x in a if x != v]; p[ks[0]] = b; return _ret(p, len(b) != len(a))

@N.reg("KismetArrayLibrary.Array_Clear")
def _aclr(vm, o, p): p[list(p)[0]] = []

@N.reg("KismetArrayLibrary.Array_Resize")
def _ares(vm, o, p):
    a = list(_arr(p)); n = _args(p)[1]; a = a[:n] + [None] * max(0, n - len(a)); p[list(p)[0]] = a

@N.reg("KismetArrayLibrary.Array_Contains")
def _acont(vm, o, p): a = _arr(p); return _ret(p, _args(p)[1] in a)

@N.reg("KismetArrayLibrary.Array_Find")
def _afind(vm, o, p):
    a = _arr(p); v = _args(p)[1]
    return _ret(p, a.index(v) if v in a else -1)

@N.reg("KismetArrayLibrary.Array_Append")
def _aapp(vm, o, p):
    ks = list(p); p[ks[0]] = list(_arr(p)) + list(p[ks[1]] or [])

@N.reg("KismetArrayLibrary.Array_Swap")
def _aswap(vm, o, p):
    a = list(_arr(p)); ks = list(p); i, j = p[ks[1]], p[ks[2]]
    if 0 <= i < len(a) and 0 <= j < len(a):
        a[i], a[j] = a[j], a[i]
    p[ks[0]] = a

@N.reg("KismetArrayLibrary.Array_Reverse")
def _arev(vm, o, p): p[list(p)[0]] = list(reversed(_arr(p)))

@N.reg("KismetArrayLibrary.Array_ShuffleFromStream")
def _ashuf(vm, o, p):
    # UE：for i in [0, Last]: j = RandomStream.RandRange(i, Last); Swap(i, j)（i != j 时）
    ks = list(p); a = list(_arr(p)); st = p[ks[1]]
    r = _stream(st); last = len(a) - 1
    for i in range(last + 1):
        j = r.rand_range(i, last)
        if i != j:
            a[i], a[j] = a[j], a[i]
    _put(st, r); p[ks[0]] = a

@N.reg("KismetArrayLibrary.Array_Shuffle", "KismetArrayLibrary.Array_Random")
def _ashuf_unseeded(vm, o, p):
    return None   # 不带随机流：只在界面里用

@N.reg("KismetArrayLibrary.Array_Identical")
def _aid(vm, o, p): a = _args(p); return _ret(p, a[0] == a[1])

# ---------------------------------------------------------------- 映射 / 集合
@N.reg("BlueprintMapLibrary.Map_Find")
def _mfind(vm, o, p):
    ks = list(p); m = p[ks[0]] or {}; k = p[ks[1]]
    ok = k in m
    p[ks[2]] = vcopy(m[k]) if ok else _zero_like(p[ks[2]])      # 找不到：UE 把输出初始化成零值
    return _ret(p, ok)

@N.reg("BlueprintMapLibrary.Map_Contains")
def _mcont(vm, o, p): ks = list(p); return _ret(p, p[ks[1]] in (p[ks[0]] or {}))

@N.reg("BlueprintMapLibrary.Map_Add")
def _madd(vm, o, p): ks = list(p); m = dict(p[ks[0]] or {}); m[p[ks[1]]] = vcopy(p[ks[2]]); p[ks[0]] = m

@N.reg("BlueprintMapLibrary.Map_Remove")
def _mrem(vm, o, p):
    ks = list(p); m = dict(p[ks[0]] or {}); ok = p[ks[1]] in m; m.pop(p[ks[1]], None); p[ks[0]] = m; return _ret(p, ok)

@N.reg("BlueprintMapLibrary.Map_Keys")
def _mkeys(vm, o, p): ks = list(p); p[ks[1]] = list((p[ks[0]] or {}).keys())

@N.reg("BlueprintMapLibrary.Map_Values")
def _mvals(vm, o, p): ks = list(p); p[ks[1]] = list((p[ks[0]] or {}).values())

@N.reg("BlueprintMapLibrary.Map_Length")
def _mlen(vm, o, p): return _ret(p, len(_args(p)[0] or {}))

@N.reg("BlueprintMapLibrary.Map_Clear")
def _mclr(vm, o, p): p[list(p)[0]] = {}

@N.reg("BlueprintSetLibrary.Set_Add")
def _sadd(vm, o, p): ks = list(p); s = USet(p[ks[0]] or ()); s.add(p[ks[1]]); p[ks[0]] = s

@N.reg("BlueprintSetLibrary.Set_Contains")
def _scont(vm, o, p): ks = list(p); return _ret(p, p[ks[1]] in (p[ks[0]] or ()))

@N.reg("BlueprintSetLibrary.Set_Length")
def _slen(vm, o, p): return _ret(p, len(_args(p)[0] or ()))

@N.reg("BlueprintSetLibrary.Set_ToArray")
def _sarr(vm, o, p): ks = list(p); p[ks[1]] = list(p[ks[0]] or ())

# ---------------------------------------------------------------- 字符串 / 名字 / 文本
@N.reg("KismetStringLibrary.Concat_StrStr")
def _cat(vm, o, p): a = _args(p); return _ret(p, str(a[0]) + str(a[1]))

@N.reg("KismetStringLibrary.Len")
def _slen2(vm, o, p): return _ret(p, len(_args(p)[0] or ""))

@N.reg("KismetStringLibrary.Contains")
def _scont2(vm, o, p):
    a = _args(p); s, sub = a[0] or "", a[1] or ""; case = a[2] if len(a) > 2 else False
    return _ret(p, (sub in s) if case else (sub.lower() in s.lower()))

@N.reg("KismetStringLibrary.StartsWith")
def _sw(vm, o, p): a = _args(p); return _ret(p, (a[0] or "").lower().startswith((a[1] or "").lower()))

@N.reg("KismetStringLibrary.EndsWith")
def _ew(vm, o, p): a = _args(p); return _ret(p, (a[0] or "").lower().endswith((a[1] or "").lower()))

@N.reg("KismetStringLibrary.IsEmpty")
def _sempty(vm, o, p): return _ret(p, not _args(p)[0])

@N.reg("KismetStringLibrary.Replace")
def _srep(vm, o, p): a = _args(p); return _ret(p, (a[0] or "").replace(a[1] or "", a[2] or ""))

@N.reg("KismetStringLibrary.ToLower")
def _slow(vm, o, p): return _ret(p, (_args(p)[0] or "").lower())

@N.reg("KismetStringLibrary.ToUpper")
def _sup(vm, o, p): return _ret(p, (_args(p)[0] or "").upper())

@N.reg("KismetStringLibrary.Split")
def _ssplit(vm, o, p):
    ks = list(p); s, d = p[ks[0]] or "", p[ks[1]] or ""
    i = s.find(d); ok = i >= 0
    p[ks[2]], p[ks[3]] = (s[:i], s[i + len(d):]) if ok else (s, "")
    return _ret(p, ok)

@N.reg("KismetStringLibrary.ParseIntoArray")
def _sparse(vm, o, p):
    ks = list(p); s, d, cull = p[ks[0]] or "", p[ks[1]] or " ", p[ks[2]]
    xs = s.split(d); xs = [x for x in xs if x] if cull else xs
    return _ret(p, xs)

@N.reg("KismetStringLibrary.JoinStringArray")
def _sjoin(vm, o, p): a = _args(p); return _ret(p, (a[1] if len(a) > 1 else " ").join(a[0] or []))

@N.reg("KismetStringLibrary.Mid")
def _smid(vm, o, p): a = _args(p); return _ret(p, (a[0] or "")[a[1]:a[1] + a[2]])

@N.reg("KismetStringLibrary.Left")
def _sleft(vm, o, p): a = _args(p); return _ret(p, (a[0] or "")[:a[1]])

@N.reg("KismetStringLibrary.Right")
def _sright(vm, o, p): a = _args(p); return _ret(p, (a[0] or "")[-a[1]:] if a[1] else "")

@N.reg("KismetStringLibrary.Conv_StringToInt")
def _s2i(vm, o, p):
    s = (_args(p)[0] or "").strip()
    m = re.match(r"^[+-]?\d+", s)
    return _ret(p, _i32(int(m.group(0))) if m else 0)

@N.reg("KismetStringLibrary.Conv_StringToFloat", "KismetStringLibrary.Conv_StringToDouble")
def _s2f(vm, o, p):
    try:
        return _ret(p, float((_args(p)[0] or "0").strip()))
    except ValueError:
        return _ret(p, 0.0)

@N.reg("KismetTextLibrary.Format")
def _text_misc(vm, o, p):
    return _ret(p, "")                    # 界面文字，规则里只拿来判空 / 比较


@N.reg("KismetTextLibrary.TextIsEmpty")
def _text_empty(vm, o, p): return _ret(p, not (_args(p)[0] or ""))


@N.reg("KismetTextLibrary.EqualEqual_TextText")
def _text_eq(vm, o, p): a = _args(p); return _ret(p, str(a[0] or "") == str(a[1] or ""))


@N.reg("KismetTextLibrary.NotEqual_TextText")
def _text_ne(vm, o, p): a = _args(p); return _ret(p, str(a[0] or "") != str(a[1] or ""))

# ---------------------------------------------------------------- 系统
@N.reg("KismetSystemLibrary.IsValid", "KismetSystemLibrary.IsValidClass")
def _isvalid(vm, o, p): return _ret(p, _args(p)[0] is not None)

@N.reg("KismetSystemLibrary.GetFrameCount")
def _frames(vm, o, p): return _ret(p, 0)

@N.reg("KismetSystemLibrary.GetDisplayName", "KismetSystemLibrary.GetObjectName")
def _dname(vm, o, p):
    a = _args(p)[0]
    return _ret(p, a.name if isinstance(a, UObj) else str(a))

@N.reg("KismetSystemLibrary.Delay", "KismetSystemLibrary.DelayUntilNextTick", "KismetSystemLibrary.RetriggerableDelay")
def _delay(vm, o, p):
    li = p.get("LatentInfo") or next((v for v in p.values() if isinstance(v, dict) and "Linkage" in v), None)
    if li and isinstance(li.get("CallbackTarget"), UObj):
        vm.latent.append((li["CallbackTarget"], li.get("ExecutionFunction"), li.get("Linkage")))
    return None

@N.reg("KismetSystemLibrary.IsServer", "KismetSystemLibrary.IsDedicatedServer", "KismetSystemLibrary.IsStandalone",
       "KismetSystemLibrary.IsPackagedForDistribution")
def _false(vm, o, p): return _ret(p, False)

# ---------------------------------------------------------------- 时间（FDateTime / FTimespan 都是 {Ticks}，100ns 为单位）
def _ticks(v):
    return int((v or {}).get("Ticks", 0)) if isinstance(v, dict) else int(v or 0)


@N.reg("KismetMathLibrary.LessEqual_DateTimeDateTime")
def _dt_le(vm, o, p): a = _args(p); return _ret(p, _ticks(a[0]) <= _ticks(a[1]))

@N.reg("KismetMathLibrary.Less_DateTimeDateTime")
def _dt_lt(vm, o, p): a = _args(p); return _ret(p, _ticks(a[0]) < _ticks(a[1]))

@N.reg("KismetMathLibrary.GreaterEqual_DateTimeDateTime")
def _dt_ge(vm, o, p): a = _args(p); return _ret(p, _ticks(a[0]) >= _ticks(a[1]))

@N.reg("KismetMathLibrary.Greater_DateTimeDateTime")
def _dt_gt(vm, o, p): a = _args(p); return _ret(p, _ticks(a[0]) > _ticks(a[1]))

@N.reg("KismetMathLibrary.NotEqual_DateTimeDateTime")
def _dt_ne(vm, o, p): a = _args(p); return _ret(p, _ticks(a[0]) != _ticks(a[1]))

@N.reg("KismetMathLibrary.Add_DateTimeTimespan")
def _dt_add(vm, o, p): a = _args(p); return _ret(p, {"Ticks": _ticks(a[0]) + _ticks(a[1])})

@N.reg("KismetMathLibrary.Subtract_DateTimeTimespan")
def _dt_sub(vm, o, p): a = _args(p); return _ret(p, {"Ticks": _ticks(a[0]) - _ticks(a[1])})

@N.reg("KismetMathLibrary.FromSeconds")
def _ts_secs(vm, o, p): return _ret(p, {"Ticks": int(round(float(_args(p)[0] or 0) * 10_000_000))})

@N.reg("GameplayStatics.GetRealTimeSeconds")
def _realtime(vm, o, p):
    # 离线重放没有真实时间：会话的 server_time_on_logon 直接设成对局时间（World.set_session），这里取 0
    return _ret(p, 0.0)


@N.reg("GameplayStatics.GetAllActorsOfClass")
def _allactors(vm, o, p):
    ks = list(p); cls = p.get("ActorClass", p[ks[1]] if len(ks) > 1 else None)
    nm = getattr(cls, "name", None)
    p[ks[-1]] = list(vm.actors_of(nm)) if nm else []

@N.reg("GameplayStatics.GetActorOfClass")
def _oneactor(vm, o, p):
    ks = list(p); cls = p.get("ActorClass", p[ks[1]] if len(ks) > 1 else None)
    nm = getattr(cls, "name", None)
    hit = vm.actors_of(nm) if nm else ()
    return _ret(p, hit[0] if hit else None)

@N.reg("KismetSystemLibrary.DoesImplementInterface")
def _impl(vm, o, p): return _ret(p, _args(p)[0] is not None)

@N.reg("Object.ExecuteUbergraph")
def _uber(vm, o, p): return None


from . import card_natives  # noqa: E402,F401  注册 BaseCardObject / FunctionLibrary 的原生函数
