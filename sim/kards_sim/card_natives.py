"""BaseCardObject / FunctionLibrary 的原生函数（游戏 C++，没有字节码）。

语义来自 2026-11-19 反汇编游戏客户端（game_build eecda7efaba911a6）：docs/SIMULATOR.md 第 1.6 节。要点：
- 攻击 / 攻击加成 / 防御（= 当前血量）/ 费用 / 费用加成在对象尾部加密存放（0x55C 起），蓝图只通过 getAndDecrypt* /
  setAndEncrypt*(值, key1, key2, FrameCount) 读写。这里存成明文字段 _enc_*；未初始化时游戏返回攻击 -100、防御 / 费用 100。
- 类型判断不读 Type 字段，而是比较加密的类型哈希；等价于按 Type 判断，再加 customName1 里的 "isAlsoXxx" 属性。
- 关键字（getHasGuard 等）= 卡面布尔字段，或 receivedAbilitiesFromCards[关键字] 里给予者数 > 0。
"""
from .natives import N, _ret, _args
from .vm import UObj

# ETypeEnum：1 location 2 order 3 tank 4 fighter 5 bomber 6 infantry 7 artillery 8 antiair 9 antitank 10 tankdestroyer 11 gotcha
UNIT_TYPES = {3, 4, 5, 6, 7, 8, 9, 10}
GROUND_TYPES = {3, 6, 7, 8, 9, 10}
AIR_TYPES = {4, 5}
# ECardLocationEnum：1/2 牌库 3/4 手牌 5/6 总部 7 前线 8 弃牌 9 牌库
BOARD_LOCS = {5, 6, 7}
HAND_LOCS = {3, 4}
DECK_LOCS = {1, 2}

ENC_UNSET = {"attack": -100, "attackBuff": 0, "defense": 100, "kredits": 100, "kreditsBuff": 0}


def _card(o):
    return o.props if isinstance(o, UObj) else {}


def enc_get(o, field):
    v = _card(o).get("_enc_" + field)
    return ENC_UNSET[field] if v is None else v


def enc_set(o, field, v):
    _card(o)["_enc_" + field] = int(v)


def clamp99(v):
    return max(0, min(99, v))


def _custom_attrs(o, which=1):
    s = _card(o).get("customName%d" % which) or "None"
    if s == "None":
        return []
    return [x for x in str(s).split(";") if x]


def custom_has(o, attr, which=1):
    a = (attr or "").lower()
    return len(attr or "") > 0 and any(x.lower() == a for x in _custom_attrs(o, which))


def _reg_bool(name, fn):
    def run(vm, o, p, fn=fn):
        return _ret_first_out(p, fn(vm, o, p))
    N.reg("BaseCardObject." + name)(run)


def _ret_first_out(p, v):
    """BaseCardObject 的判断函数多用输出参数（isIt / doesIt …）而不是返回值：写到最后一个参数"""
    if p:
        p[list(p)[-1]] = v
    return v


def _type_is(t, also=None):
    def f(vm, o, p):
        c = _card(o)
        return c.get("Type") == t or (also is not None and custom_has(o, also))
    return f


for _n, _t, _also in [("IsTank", 3, "isAlsoTank"), ("IsFighter", 4, "isAlsoFighter"), ("IsBomber", 5, "isAlsoBomber"),
                      ("IsInfantry", 6, "isAlsoInfantry"), ("IsArtillery", 7, "isAlsoArtillery"), ("IsAntiAir", 8, None),
                      ("IsLocation", 1, None), ("IsOrder", 2, None), ("IsGotcha", 11, None)]:
    _reg_bool(_n, _type_is(_t, _also))

_reg_bool("IsUnit", lambda vm, o, p: _card(o).get("Type") in UNIT_TYPES)
_reg_bool("IsGroundUnit", lambda vm, o, p: _card(o).get("Type") in GROUND_TYPES)
_reg_bool("IsAirUnit", lambda vm, o, p: _card(o).get("Type") in AIR_TYPES)
_reg_bool("IsLocatedOnBoard", lambda vm, o, p: _card(o).get("Location") in BOARD_LOCS)
_reg_bool("IsLocatedInHand", lambda vm, o, p: _card(o).get("Location") in HAND_LOCS)
_reg_bool("IsLocatedInDeck", lambda vm, o, p: _card(o).get("Location") in DECK_LOCS)
_reg_bool("IsPinned", lambda vm, o, p: _card(o).get("pinnedTurns", 0) > 0)
_reg_bool("HasAttackLeft", lambda vm, o, p: _card(o).get("attackLeft", 0) > 0)
_reg_bool("HasMovementLeft", lambda vm, o, p: _card(o).get("movementLeft", 0) > 0)
_reg_bool("IsExile", lambda vm, o, p: _card(o).get("exileNation", 0) != 0)
_reg_bool("IsChooseOneCard", lambda vm, o, p: len(_card(o).get("chooseOneCards") or []) != 0)
_reg_bool("IsUnrevealedCovertCard", lambda vm, o, p: bool(_card(o).get("hasCovert")) and not _card(o).get("isRevealed"))
_reg_bool("IsDamaged", lambda vm, o, p: enc_get(o, "defense") < _card(o).get("maxDefense", 0))
_reg_bool("IsSameSideUnit", lambda vm, o, p: _card(o).get("Type") in UNIT_TYPES and _args(p)[0] == _card(o).get("side"))
_reg_bool("CanMoveAndAttackInTheSameTurn", lambda vm, o, p: _has_kw(o, "blitz", "hasBlitz") or custom_has(o, "CanMoveAndAttackInTheSameTurn"))
_reg_bool("CustomName1HasAttribute", lambda vm, o, p: custom_has(o, _args(p)[0], 1))
_reg_bool("CustomName2HasAttribute", lambda vm, o, p: custom_has(o, _args(p)[0], 2))


@N.reg("BaseCardObject.GetOppositeSide")
def _opp(vm, o, p):
    s = _card(o).get("side")
    return _ret_first_out(p, 2 if s == 1 else 1 if s == 2 else 0)


def _side_query(vm, o, fn):
    cf = _card(o).get("cardFunction")
    if not isinstance(cf, UObj):
        return 0
    _, outs = vm.call(cf, fn)
    return next(iter(outs.values()), 0) if outs else 0


@N.reg("BaseCardObject.IsSideActive")
def _side_active(vm, o, p):
    want = _args(p)[0]
    s = _side_query(vm, o, "GetPlayingSide")
    return _ret_first_out(p, s == want and s != 0)


@N.reg("BaseCardObject.IsOwnedByClientSide")
def _owned_client(vm, o, p):
    s = _side_query(vm, o, "GetClientSide")
    return _ret_first_out(p, s == _card(o).get("side") and s != 0)


# ---------------------------------------------------------------- 关键字：布尔字段或别的卡给予
def _has_kw(o, key, field):
    c = _card(o)
    if c.get(field):
        return True
    rec = (c.get("receivedAbilitiesFromCards") or {}).get(key)
    return bool(rec and len(rec.get("CardsGivingAbility") or []) > 0)


for _n, _k, _f in [("getHasGuard", "guard", "hasGuard"), ("getHasBlitz", "blitz", "hasBlitz"), ("getHasAmbush", "ambush", "hasAmbush"),
                   ("getHasAlpine", "alpine", "hasAlpine"), ("getHasFury", "fury", "hasFury"), ("getHasShock", "shock", "hasShock"),
                   ("getHasSmokescreen", "smokescreen", "hasSmokescreen"), ("getHasImmune", "immune", "isImmune")]:
    _reg_bool(_n, lambda vm, o, p, _k=_k, _f=_f: _has_kw(o, _k, _f))


@N.reg("BaseCardObject.HasCustomAbility")
def _hca(vm, o, p):
    rec = (_card(o).get("receivedAbilitiesFromCards") or {}).get(_args(p)[0])
    return _ret_first_out(p, bool(rec and len(rec.get("CardsGivingAbility") or []) > 0))


@N.reg("BaseCardObject.HasCustomAbilityFromCard")
def _hcaf(vm, o, p):
    a = _args(p)
    rec = (_card(o).get("receivedAbilitiesFromCards") or {}).get(a[0])
    return _ret_first_out(p, bool(rec and a[1] in (rec.get("CardsGivingAbility") or [])))


@N.reg("BaseCardObject.isBuffedByCard")
def _buffed(vm, o, p):
    return _ret_first_out(p, _args(p)[0] in (_card(o).get("buffsFromCards") or {}))


def _temp_buff(key):
    def run(vm, o, p):
        b = (_card(o).get("buffsFromCards") or {}).get(_args(p)[0])
        v = 0
        if isinstance(b, dict):
            e = (b.get("BuffMap") or {}).get(key)
            if isinstance(e, dict):
                v = next((x for x in e.values() if isinstance(x, int)), 0)   # 值结构体 +0x10 的整数
            elif isinstance(e, int):
                v = e
        return _ret_first_out(p, v)
    return run


N.reg("BaseCardObject.getAttackTempBuffAmount")(_temp_buff("attack_tempBuffGive"))
N.reg("BaseCardObject.getKreditTempBuffAmount")(_temp_buff("kredit_tempBuffGive"))


@N.reg("BaseCardObject.getCardsBuffedByThisCard")
def _buffed_by(vm, o, p):
    return _ret_first_out(p, list(_card(o).get("cardsBuffedByThisCard") or []))


# ---------------------------------------------------------------- 加密数值
for _fld, _nm in [("attack", "Attack"), ("attackBuff", "AttackBuff"), ("defense", "Defense"), ("kredits", "Kredit"), ("kreditsBuff", "KreditBuff")]:
    N.reg("BaseCardObject.getAndDecrypt" + _nm)(lambda vm, o, p, _fld=_fld: _ret_first_out(p, enc_get(o, _fld)))
    N.reg("BaseCardObject.setAndEncrypt" + _nm)(lambda vm, o, p, _fld=_fld: enc_set(o, _fld, _args(p)[0]))


@N.reg("BaseCardObject.InitializeEncryption")
def _init_enc(vm, o, p):
    c = _card(o)
    for f in ("attack", "attackBuff", "defense", "kredits", "kreditsBuff"):
        enc_set(o, f, c.get(f, 0) or 0)


@N.reg("BaseCardObject.setEncryptionKey", "BaseCardObject.InitStaticGameplayTags", "BaseCardObject.SetImageDataTableRow")
def _noop_card(vm, o, p):
    return None


@N.reg("BaseCardObject.getTotalAttack")
def _tatk(vm, o, p):
    return _ret_first_out(p, clamp99(enc_get(o, "attack") + enc_get(o, "attackBuff")))


@N.reg("BaseCardObject.getTotalDefense")
def _tdef(vm, o, p):
    return _ret_first_out(p, clamp99(enc_get(o, "defense")))


@N.reg("BaseCardObject.getTotalKreditCost")
def _tkr(vm, o, p):
    return _ret_first_out(p, clamp99(enc_get(o, "kredits") + enc_get(o, "kreditsBuff")))


@N.reg("BaseCardObject.getTotalHeavyArmor")
def _tha(vm, o, p):
    c = _card(o)
    return _ret_first_out(p, max(0, min(3, c.get("heavyArmor", 0) + c.get("heavyArmorBuff", 0))))


@N.reg("BaseCardObject.getTotalOperationCost")
def _top(vm, o, p):
    c = _card(o)
    return _ret_first_out(p, max(0, c.get("operationCost", 0) + c.get("operationCostBuff", 0)))


@N.reg("BaseCardObject.IsVeteran")
def _vet(vm, o, p):
    ignore = _args(p)[0]
    c = _card(o)
    if not ignore and c.get("isSuppressed"):
        return _ret_first_out(p, False)
    return _ret_first_out(p, "veteran" in (c.get("customJson") or {}))


@N.reg("BaseCardObject.GetCombatKeywords")
def _kws(vm, o, p):
    # 顺序与游戏一致：1 blitz? … 由各 getHas* 依次判断后追加枚举值（反汇编：调用顺序 → 值 1,2,3,4,6,7，重甲 > 0 再加 5）
    order = [(1, "blitz", "hasBlitz"), (2, "fury", "hasFury"), (3, "ambush", "hasAmbush"), (4, "guard", "hasGuard"),
             (6, "shock", "hasShock"), (7, "smokescreen", "hasSmokescreen")]
    out = [v for v, k, f in order if _has_kw(o, k, f)]
    c = _card(o)
    if max(0, min(3, c.get("heavyArmor", 0) + c.get("heavyArmorBuff", 0))) > 0:
        out.append(5)
    ks = list(p)
    p[ks[0]] = out
    if len(ks) > 1:
        p[ks[1]] = len(out)
    return None


def _mk_cn(which, add):
    def run(vm, o, p):
        attrs = _custom_attrs(o, which)
        a = _args(p)[0]
        if add:
            attrs.append(a)
        else:
            attrs = [x for x in attrs if x.lower() != (a or "").lower()]
        _card(o)["customName%d" % which] = ";".join(attrs) if attrs else "None"
    return run


N.reg("BaseCardObject.CustomName1Add")(_mk_cn(1, True))
N.reg("BaseCardObject.CustomName2Add")(_mk_cn(2, True))
N.reg("BaseCardObject.CustomName1Remove")(_mk_cn(1, False))
N.reg("BaseCardObject.CustomName2Remove")(_mk_cn(2, False))


@N.reg("BaseCardObject.GetCustomName2Attributes")
def _cn2(vm, o, p):
    return _ret_first_out(p, _custom_attrs(o, 2))


@N.reg("BaseCardObject.WhichChooseOne")
def _which(vm, o, p):
    c = _card(o)
    return _ret_first_out(p, 1 if c.get("chooseOneIndex", 0) != 0 else 0)


@N.reg("BaseCardObject.getHasGameplayTag")
def _tag(vm, o, p):
    tag = _args(p)[0]
    t = tag.get("TagName") if isinstance(tag, dict) else tag
    tags = (_card(o).get("GameplayTags") or {}).get("GameplayTags") or []
    names = [x.get("TagName") if isinstance(x, dict) else x for x in tags]
    return _ret_first_out(p, t in names or any(str(n).startswith(str(t) + ".") for n in names))


# ---------------------------------------------------------------- FunctionLibrary
@N.reg("FunctionLibrary.EnumCompareFaction", "FunctionLibrary.EnumCompareSide", "FunctionLibrary.EnumCompareCardLocation",
       "FunctionLibrary.EnumCompareType")
def _enum_eq(vm, o, p):
    # 反汇编：setne → 返回分支枚举，0 = 相等、1 = 不等（蓝图按 Branches 分支）
    a = _args(p)
    return _ret_first_out(p, 0 if a[0] == a[1] else 1)


def static_card(vm, name):
    """GetStaticCard：卡名 → 静态卡对象（全局表，每张卡一个）；类名 = 卡名 + _C"""
    cache = vm.__dict__.setdefault("_static_cards", {})
    if name not in cache:
        cn = str(name) + "_C"
        cache[name] = vm.new(cn, register=False, name="static_" + str(name)) if cn in vm.prog.classes else None
    return cache[name]


@N.reg("FunctionLibrary.GetStaticCard")
def _static(vm, o, p):
    return _ret(p, static_card(vm, _args(p)[0]))


@N.reg("FunctionLibrary.GetStaticKredits")
def _static_kr(vm, o, p):
    c = static_card(vm, _args(p)[0])
    return _ret_first_out(p, c.props.get("kredits", 0) if c else 0)


# ---------------------------------------------------------------- kardsGameState（BP_GameState_Battle_C 的原生父类）
# 反汇编：双方费用 / 费用槽各自加密存放（未初始化时读出 -100），本地方 / 对方 / 行动方各一个字节。
# getMaxPossibleKredits 读固定字段 +0x338，值没实测，暂按游戏规则的上限 12（推测）。
def _gs(o):
    return o.props if isinstance(o, UObj) else {}


def _side_get(field):
    def run(vm, o, p):
        side = _args(p)[0]
        v = _gs(o).get("_%s_%d" % (field, side))
        return _ret_first_out(p, -100 if v is None or side not in (1, 2) else v)
    return run


def _side_set(field):
    def run(vm, o, p):
        a = _args(p)
        if a[0] in (1, 2):
            _gs(o)["_%s_%d" % (field, a[0])] = int(a[1])
    return run


N.reg("kardsGameState.getKreditBySide")(_side_get("kredit"))
N.reg("kardsGameState.getKreditSlotBySide")(_side_get("slot"))
N.reg("kardsGameState.setKreditBySide")(_side_set("kredit"))
N.reg("kardsGameState.setKreditSlotBySide")(_side_set("slot"))
N.reg("kardsGameState.GetClientSide")(lambda vm, o, p: _ret_first_out(p, _gs(o).get("_client_side", 0)))
N.reg("kardsGameState.GetOpponentSide")(lambda vm, o, p: _ret_first_out(p, _gs(o).get("_opponent_side", 0)))
N.reg("kardsGameState.GetPlayingSide")(lambda vm, o, p: _ret_first_out(p, _gs(o).get("_playing_side", 0)))
N.reg("kardsGameState.getMaxPossibleKredits")(lambda vm, o, p: _ret_first_out(p, _gs(o).get("_max_kredits", 12)))
N.reg("kardsGameState.GetEncryptionKey")(lambda vm, o, p: _ret_first_out(p, 0))
N.reg("kardsGameState.setEncryptionKey")(lambda vm, o, p: None)


@N.reg("kardsGameState.IsClientPlaying")
def _client_playing(vm, o, p):
    g = _gs(o); c, s = g.get("_client_side", 0), g.get("_playing_side", 0)
    return _ret_first_out(p, c != 0 and s != 0 and c == s)


@N.reg("kardsGameState.SetPlayingSide")
def _set_playing(vm, o, p):
    _gs(o)["_playing_side"] = _args(p)[0]


@N.reg("kardsGameState.SetupSidesInBattle")
def _setup_sides(vm, o, p):
    a = _args(p)
    _gs(o)["_client_side"], _gs(o)["_opponent_side"] = a[0], a[1]


@N.reg("CombatHelperFunctions.GetTheOtherSide")
def _other_side(vm, o, p):
    s = _args(p)[0]
    return _ret_first_out(p, 2 if s == 1 else 1 if s == 2 else 0)


# ---------------------------------------------------------------- 引擎：对象与世界
@N.reg("GameplayStatics.GetObjectClass")
def _objcls(vm, o, p):
    a = _args(p)[0]
    return _ret(p, a.cls if isinstance(a, UObj) else None)


@N.reg("GameplayStatics.SpawnObject")
def _spawn(vm, o, p):
    cls = _args(p)[0]
    return _ret(p, vm.new(cls) if cls is not None and hasattr(cls, "chain") else None)


@N.reg("GameplayStatics.GetGameState")
def _getgs(vm, o, p):
    return _ret(p, vm.refs.get("gamestate"))


@N.reg("GameplayStatics.GetGameMode")
def _getgm(vm, o, p):
    return _ret(p, vm.refs.get("logic"))


@N.reg("MatchControllerV2.GetMatchController")
def _getmc(vm, o, p):
    return _ret(p, vm.refs.get("matchcontroller"))



# ---------------------------------------------------------------- 与规则无关、按空值处理的引擎 / 数据函数
@N.reg("FunctionLibrary.GetStaticCampaignName")
def _campaign_name(vm, o, p):
    return _ret_first_out(p, "")          # 战役名：天梯里为空（TextIsEmpty 为真 → 不改 campaignName）


@N.reg("SubsystemBlueprintLibrary.GetEngineSubsystem", "SubsystemBlueprintLibrary.GetGameInstanceSubsystem")
def _subsystem(vm, o, p):
    return _ret(p, None)                  # 日志 / 配置子系统：上下文为空，调用跳过


@N.reg("KismetSystemLibrary.IsValidInterface")
def _valid_iface(vm, o, p):
    return _ret(p, _args(p)[0] is not None)


@N.reg("DataTableFunctionLibrary.GetDataTableRowFromName")
def _dt_row(vm, o, p):
    return _ret(p, False)                 # 卡图等数据表：没导出，按“没找到”处理
