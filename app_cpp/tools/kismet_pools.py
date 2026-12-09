"""卡牌蓝图字节码 → 生成候选：候选池循环的解释器 + 卡名常量数据流。配合 kismet.py 的反汇编使用。

两类来源：
  1. 候选池循环：遍历 BP_CardFunctions_C.GetAllActiveStaticCards 结果的循环（开发 / 随机 / 三选一）。
     对每张静态卡执行一遍循环体，任一执行路径能把它 Array_Add 进数组就算候选。离线无法确定的条件
     （来源卡所在方的主国、对局状态、JSON 字段）两条分支都走，结果是上界，并标记 dynamic。
  2. 卡名常量：流到 SpawnCardInHandBySide / SpawnCardInDeckBySide 卡名参数、或 GetChooseSpawnCards 里
     GetStaticCard 参数的 FName 常量（赋值 / switch / 数组字面量 / Array_Get 传递）。
"""

# 卡牌枚举（运行时 UEnum，--diag-enums 可查）
#   ETypeEnum: location=1 order=2 tank=3 fighter=4 bomber=5 infantry=6 artillery=7 antiair=8 antitank=9
#              tankdestroyer=10 gotcha=11 wildcard=12
UNIT_TYPES = {3, 4, 5, 6, 7, 8, 9, 10}
TYPE_COUNTERMEASURE = 11      # ETypeEnum.gotcha = 反制
# BP_CardFunctions_C.GetAllActiveStaticCards(includeNotAttainable, includeReserved)（字节码实测）：
#   卡组 1 / 8–10 / 12 / 13 / 15–22 为可获得；2–7（特殊 / 只能生成 / 候选 / 占位 / 早期扩展）只在
#   includeNotAttainable 时收录；0 / 11 / 14 / 23 不收录（22 为 CallToArms 扩展）。
#   reserved 的牌只在 includeReserved 时收录（调用处传的是“来源卡自己是否 reserved”）。黑名单是运行时的，忽略。
ATTAINABLE_SETS = {1, 8, 9, 10, 12, 13, 15, 16, 17, 18, 19, 20, 21, 22}
NOT_ATTAINABLE_SETS = {2, 3, 4, 5, 6, 7}


def active_static_cards(cards, include_not_attainable, include_reserved):
    out = []
    for c in cards:
        s = c["set"]
        if s not in ATTAINABLE_SETS and not (include_not_attainable and s in NOT_ATTAINABLE_SETS):
            continue
        if c["reserved"] == 1 and not include_reserved:
            continue
        out.append(c)
    return out


class Unknown:
    """离线无法确定的值"""
    def __repr__(self):
        return "UNK"


UNK = Unknown()


class Card(dict):
    """静态卡（类默认对象属性）；按卡名比较"""
    def __eq__(self, o):
        return isinstance(o, Card) and o["name"] == self["name"]

    def __hash__(self):
        return hash(self["name"])


def has_tag(card, tag):
    """FGameplayTagContainer::HasTag：自身或父标签匹配"""
    return any(t == tag or t.startswith(tag + ".") for t in card["tags"])


CARD_BOOL = {
    "IsUnit": lambda c: c["type"] in UNIT_TYPES,
    "IsTank": lambda c: c["type"] == 3,
    "IsFighter": lambda c: c["type"] == 4,
    "IsBomber": lambda c: c["type"] == 5,
    "IsAirUnit": lambda c: c["type"] in (4, 5),
    "IsInfantry": lambda c: c["type"] == 6,
    "IsArtillery": lambda c: c["type"] == 7,
    "IsAntiAir": lambda c: c["type"] == 8,
    "IsAntiTank": lambda c: c["type"] == 9,
    "IsTankDestroyer": lambda c: c["type"] == 10,
    "IsGroundUnit": lambda c: c["type"] in (3, 6, 7, 8, 9, 10),
    "IsOrder": lambda c: c["type"] == 2,
    "IsGotcha": lambda c: c["type"] == 11,
    "IsLocation": lambda c: c["type"] == 1,
    "IsExile": lambda c: c["exile"] not in (0, -1),
    "IsForecastCard": lambda c: has_tag(c, "ability.forecast"),
    "IsWeatherCard": lambda c: any(has_tag(c, "subtype." + w) for w in ("rain", "storm", "sunny")),
}
CARD_INT = {
    "getTotalKreditCost": "kredits", "getAndDecryptKredit": "kredits",
    "getTotalAttack": "attack", "getAndDecryptAttack": "attack",
    "getTotalDefense": "defense", "getAndDecryptDefense": "defense",
    "getTotalOperationCost": "op", "getExileNation": "exile",
}
CARD_MEMBER = {"faction": "faction", "Type": "type", "rarity": "rarity", "Name": "name", "cardSet": "set",
               "kredits": "kredits", "attack": "attack", "defense": "defense", "operationCost": "op",
               "exileNation": "exile"}
CMP = {"EqualEqual": lambda a, b: a == b, "NotEqual": lambda a, b: a != b, "Less": lambda a, b: a < b,
       "Greater": lambda a, b: a > b, "LessEqual": lambda a, b: a <= b, "GreaterEqual": lambda a, b: a >= b}
ARITH = {"Add": lambda a, b: a + b, "Subtract": lambda a, b: a - b, "Multiply": lambda a, b: a * b,
         "Max": max, "Min": min}


def _and(xs):
    if any(x is False for x in xs):
        return False
    if any(x is UNK for x in xs):
        return UNK
    return all(bool(x) for x in xs)


def _or(xs):
    if any(x is True for x in xs):
        return True
    if any(x is UNK for x in xs):
        return UNK
    return any(bool(x) for x in xs)


def _not(x):
    return UNK if x is UNK else not x


def _static_card_vars(stmts, cards, source_reserved, force_reserved=False):
    """变量 → 该变量持有的静态卡数组（GetAllActiveStaticCards 的输出参数及其别名）；dynamic：参数不确定"""
    out, dynamic = {}, False

    def arg_bool(e):
        if e[0] == "const" and isinstance(e[1], (bool, int)):
            return bool(e[1])
        if e[0] == "var" and "isCardReserved" in e[1]:
            return source_reserved
        return None

    for _, s in stmts:
        e = s[1] if s[0] == "expr" else s[2] if s[0] == "let" else None
        if e and e[0] == "call" and e[1] == "GetAllActiveStaticCards" and len(e[3]) >= 3 and e[3][-1][0] == "var":
            na, rs = arg_bool(e[3][0]), arg_bool(e[3][1])
            if na is None or rs is None:
                dynamic = True
            out[e[3][-1][1]] = active_static_cards(cards, bool(na), True if rs is None or force_reserved else rs)
    changed = True
    while changed:
        changed = False
        for _, s in stmts:
            if s[0] == "let" and s[1][0] == "var" and s[2][0] == "var" and s[2][1] in out and s[1][1] not in out:
                out[s[1][1]] = out[s[2][1]]
                changed = True
    return out, dynamic


class PoolFinder:
    MAX_PATHS = 64          # 每张卡在循环体里最多分叉的路径数；超出按“可能加入”处理
    MAX_STEPS = 4000

    def __init__(self, stmts, cards, by_name, source_reserved, force_reserved=False):
        """force_reserved：按预备模式算（静态卡池收录 reserved 的牌，不管来源卡是否 reserved）"""
        self.st = stmts
        self.at = {off: i for i, (off, _) in enumerate(stmts)}
        self.by_name, self.src_res = by_name, source_reserved
        self.static_vars, self.dynamic = _static_card_vars(stmts, cards, source_reserved, force_reserved)

    def loops(self):
        """→ [(循环体首条语句下标, 循环增量偏移, 静态卡数组)]：push_flow INC 之后几条语句内取了
        Array_Get(静态卡数组, …)（ForEach 宏展开：循环体可能先算几个与元素无关的值）"""
        out = []
        for i in range(len(self.st) - 1):
            s = self.st[i][1]
            if s[0] != "push":
                continue
            for j in range(i + 1, min(i + 8, len(self.st))):
                n = self.st[j][1]
                if n[0] in ("push", "pop", "popifnot", "jump", "jifnot", "return", "end"):
                    break
                c = n[1] if n[0] == "expr" else None
                if c and c[0] == "call" and c[1] == "Array_Get" and c[3] and c[3][0][0] == "var" \
                        and c[3][0][1] in self.static_vars:
                    out.append((i + 1, s[1], self.static_vars[c[3][0][1]]))
                    break
        return out

    # ---- 求值（env：变量 → 值；"__adds" 收集本条语句里的 Array_Add）
    def ev(self, e, env):
        k = e[0]
        if k in ("const", "name"):
            return e[1]
        if k == "var":
            return env.get(e[1], UNK)
        if k == "member":
            o = self.ev(e[1], env)
            return o[CARD_MEMBER[e[2]]] if isinstance(o, Card) and e[2] in CARD_MEMBER else UNK
        if k == "struct":
            vals = [self.ev(x, env) for x in e[2]]
            return vals[0] if len(vals) == 1 else UNK          # GameplayTag{TagName}
        if k == "cast":
            return self.ev(e[1], env)
        if k == "call":
            return self.call(e, env)
        return UNK

    def call(self, e, env):
        fn, ctx, args = e[1], e[2], e[3]
        outv = args[-1][1] if args and args[-1][0] == "var" and args[-1][1].startswith("CallFunc_") else None
        ctxv = self.ev(ctx, env) if ctx is not None else None

        def ret(r):
            if outv:
                env[outv] = r
            return r

        if isinstance(ctxv, Card):
            if fn in CARD_BOOL:
                return ret(CARD_BOOL[fn](ctxv))
            if fn in CARD_INT:
                return ret(ctxv[CARD_INT[fn]])
            if fn == "getHasGameplayTag":
                t = self.ev(args[0], env)
                return ret(has_tag(ctxv, t) if isinstance(t, str) else UNK)
            return ret(UNK)
        if fn == "IsCardReserved":
            return ret(self.src_res)
        if fn == "GetStaticCard":
            n = self.ev(args[0], env)
            return ret(self.by_name.get(n, UNK) if isinstance(n, str) else UNK)
        if fn in ("EnumCompareFaction", "EnumCompareSide"):
            a, b = self.ev(args[0], env), self.ev(args[1], env)
            return ret(UNK if a is UNK or b is UNK else (0 if a == b else 1))   # 0 = 相等分支
        if fn == "Array_Add":
            if args and args[0][0] == "var":
                env.setdefault("__adds", []).append((args[0][1], self.ev(args[1], env)))
            return UNK
        vals = [self.ev(a, env) for a in args]
        base = fn.split("_", 1)[0]
        if base in CMP and len(vals) >= 2:
            a, b = vals[0], vals[1]
            if a is UNK or b is UNK:
                return UNK
            try:
                return CMP[base](a, b)
            except TypeError:
                return UNK
        if fn == "BooleanAND":
            return _and(vals[:2])
        if fn == "BooleanOR":
            return _or(vals[:2])
        if fn == "BooleanNAND":
            return _not(_and(vals[:2]))
        if fn == "BooleanNOR":
            return _not(_or(vals[:2]))
        if fn == "Not_PreBool":
            return _not(vals[0])
        if base in ARITH and len(vals) >= 2:
            a, b = vals[0], vals[1]
            if a is UNK or b is UNK:
                return UNK
            try:
                return ARITH[base](a, b)
            except TypeError:
                return UNK
        return ret(UNK)                      # 不认识的函数：输出参数未知

    def run_body(self, start, inc, card):
        """→ (加入了这张卡的数组名集合, 是否走过未知分支)"""
        hit, saw_unk = set(), False
        paths, n_paths = [(start, [], {})], 0

        def leave(flow):
            """弹出执行流；回到循环增量 / 流栈空 = 本次迭代结束（None）"""
            if not flow:
                return None
            t = flow.pop()
            return None if t == inc else self.at.get(t)

        while paths:
            pc, flow, env = paths.pop()
            n_paths += 1
            if n_paths > self.MAX_PATHS:
                return hit | {"*"}, True
            steps = 0
            while pc is not None and pc < len(self.st) and steps < self.MAX_STEPS:
                steps += 1
                _, s = self.st[pc]
                k = s[0]
                if k == "expr":
                    c = s[1]
                    if c[0] == "call" and c[1] == "Array_Get" and c[3] and c[3][0][0] == "var" \
                            and c[3][0][1] in self.static_vars and c[3][-1][0] == "var":
                        env[c[3][-1][1]] = card
                    else:
                        self.ev(c, env)
                    pc += 1
                elif k == "let":
                    v = self.ev(s[2], env)
                    if s[1][0] == "var":
                        env[s[1][1]] = v
                    pc += 1
                elif k == "jump":
                    pc = None if s[1] == inc else self.at.get(s[1])
                elif k == "jifnot":
                    c = self.ev(s[1], env)
                    tgt = None if s[2] == inc else self.at.get(s[2])
                    if c is UNK:
                        saw_unk = True
                        paths.append((tgt, list(flow), dict(env)))
                        pc += 1
                    else:
                        pc = pc + 1 if c else tgt
                elif k == "push":
                    flow.append(s[1])
                    pc += 1
                elif k == "pop":
                    pc = leave(flow)
                elif k == "popifnot":
                    c = self.ev(s[1], env)
                    if c is UNK:
                        saw_unk = True
                        paths.append((pc + 1, list(flow), dict(env)))
                        c = False
                    pc = pc + 1 if c else leave(flow)
                else:                                   # return / end / cjump：本次迭代结束
                    pc = None
                for arr, v in env.pop("__adds", []):
                    if v == card:
                        hit.add(arr)
        return hit, saw_unk

    def pools(self):
        """→ ({数组名: [Card]}, 是否含未知条件）"""
        out, unk = {}, False
        for start, inc, arr in self.loops():
            for card in arr:
                hit, u = self.run_body(start, inc, card)
                unk |= u
                for a in hit:
                    lst = out.setdefault(a, [])
                    if card not in lst:
                        lst.append(card)
        return out, unk or self.dynamic


def _names_reaching(funcs):
    """类内全部函数：变量 → 可能取到的 FName 常量。返回 (表, names_of)"""
    vals = {}

    def names_of(e):
        k = e[0]
        if k == "name":
            return {e[1]}
        if k == "var":
            return set(vals.get(e[1], ()))
        if k == "switch":
            s = set(names_of(e[3]))
            for _, v in e[2]:
                s |= names_of(v)
            return s
        if k == "array":
            s = set()
            for x in e[1]:
                s |= names_of(x)
            return s
        if k == "member" and e[2] == "Name" and e[1][0] == "call" and e[1][1] == "GetStaticCard" and e[1][3]:
            return names_of(e[1][3][0])
        if k == "member" and e[2] == "Name" and e[1][0] == "var":
            return set(vals.get("@" + e[1][1], ()))
        return set()

    for _ in range(6):                                # 不动点（赋值链很短）
        for stmts in funcs.values():
            for _, s in stmts:
                if s[0] == "let" and s[1][0] == "var":
                    vals.setdefault(s[1][1], set()).update(names_of(s[2]))
                e = s[1] if s[0] == "expr" else None
                if not e or e[0] != "call":
                    continue
                a = e[3]
                if e[1] == "Array_Get" and len(a) >= 3 and a[0][0] == "var" and a[-1][0] == "var":
                    vals.setdefault(a[-1][1], set()).update(vals.get(a[0][1], ()))
                if e[1] == "GetStaticCard" and len(a) >= 2 and a[-1][0] == "var":
                    vals.setdefault("@" + a[-1][1], set()).update(names_of(a[0]))
    return vals, names_of


def spawn_info(funcs):
    """→ {"hand"/"deck": 卡名常量集合, "dyn_hand"/"dyn_deck": 是否有取自运行时卡牌的名字（随机 / 复制）,
           "enemy_hand"/"enemy_deck": 放进对手手牌 / 卡组的卡名常量, "count_dyn": 洗入卡组的张数不是常量,
           "choose": GetChooseSpawnCards 里 GetStaticCard 指名的牌, "board": 是否有放到战场的生成}"""
    _, names_of = _names_reaching(funcs)
    out = {"hand": set(), "deck": set(), "dyn_hand": False, "dyn_deck": False, "choose": set(), "board": False,
           "enemy_hand": set(), "enemy_deck": set(), "count_dyn": False}

    def walk(e, fn):
        if not isinstance(e, tuple) or not e:
            return
        if e[0] == "call":
            where = {"SpawnCardInHandBySide": "hand", "SpawnCardInDeckBySide": "deck"}.get(e[1])
            if where and len(e[3]) >= 2:
                ns = {n for n in names_of(e[3][1]) if n.startswith("card_")}
                # SpawnCardInDeckBySide 的第 4 个参数是张数：不是常量 = 张数取决于对局
                # （武装抵抗：溢出伤害；第 4 阿尔卑斯团、征召兵：按计数算）
                if where == "deck" and len(e[3]) > 3 and not (isinstance(e[3][3], tuple) and e[3][3][:1] == ("const",)):
                    out["count_dyn"] = True
                # 第 1 个参数是归属方：GetOppositeSide = 放进对手的手牌 / 卡组（解放的“抵抗”、航母战）
                if "GetOppositeSide" in repr(e[3][0]):
                    out["enemy_" + where] |= ns
                else:
                    out[where] |= ns
                    if not ns:
                        out["dyn_" + where] = True
            if e[1] in ("SpawnCardOnBattlefield", "SpawnCardInFrontline", "SpawnMultipleCardsOnBattlefield"):
                out["board"] = True
            if e[1] == "GetStaticCard" and fn == "GetChooseSpawnCards" and e[3]:
                out["choose"] |= {n for n in names_of(e[3][0]) if n.startswith("card_")}
        for x in e[1:]:
            if isinstance(x, tuple):
                walk(x, fn)
            elif isinstance(x, list):
                for y in x:
                    walk(y, fn)

    for fn, stmts in funcs.items():
        for _, s in stmts:
            walk(s, fn)
    return out
