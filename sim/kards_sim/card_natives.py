"""BaseCardObject / FunctionLibrary 的原生函数（游戏 C++，没有字节码）。

语义来自 2026-11-19 反汇编游戏客户端（game_build eecda7efaba911a6）：docs/SIMULATOR.md 第 1.6 节。要点：
- 攻击 / 攻击加成 / 防御（= 当前血量）/ 费用 / 费用加成在对象尾部加密存放（0x55C 起），蓝图只通过 getAndDecrypt* /
  setAndEncrypt*(值, key1, key2, FrameCount) 读写。这里存成明文字段 _enc_*；未初始化时游戏返回攻击 -100、防御 / 费用 100。
- 类型判断不读 Type 字段，而是比较加密的类型哈希；等价于按 Type 判断，再加 customName1 里的 "isAlsoXxx" 属性。
- 关键字（getHasGuard 等）= 卡面布尔字段，或 receivedAbilitiesFromCards[关键字] 里给予者数 > 0。
"""
import json
import math
import re

from .natives import N, _ret, _args
from .vm import UObj, USet, vcopy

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


def _has_ability(o, key):
    rec = (_card(o).get("receivedAbilitiesFromCards") or {}).get(key)
    return bool(rec and len(rec.get("CardsGivingAbility") or []) > 0)


# 反汇编（2026-11-26）：customName1 里有这个属性，或别的卡给予了同名能力（HasCustomAbility）
_reg_bool("HasCantAttack", lambda vm, o, p: custom_has(o, "cantAttack") or _has_ability(o, "cantAttack"))
_reg_bool("HasCantAttackType", lambda vm, o, p: custom_has(o, "cantAttack:" + str(_args(p)[0] or ""))
          or _has_ability(o, "cantAttack:" + str(_args(p)[0] or "")))
_reg_bool("HasCantBeAttackedBy", lambda vm, o, p: custom_has(o, "cantBeAttackedBy:" + str(_args(p)[0] or ""))
          or _has_ability(o, "cantBeAttackedBy:" + str(_args(p)[0] or "")))
_reg_bool("HasIntel", lambda vm, o, p: (_card(o).get("cipher") or 0) > 0)
_reg_bool("HasCampaignUpgrade", lambda vm, o, p: _args(p)[0] in (_card(o).get("activeUpgrades") or []))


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
    lg = vm.refs.get("logic")
    hit = (lg.props.get("StaticCards") or {}).get(name) if isinstance(lg, UObj) else None
    if hit is not None:                      # 与 LoadAllStaticCards 建的静态卡是同一批对象
        return hit
    cache = vm.__dict__.setdefault("_static_cards", {})
    if name not in cache:
        cn = str(name) + "_C"
        c = vm.new(cn, register=False, name="static_" + str(name)) if cn in vm.prog.classes else None
        if c is not None:
            _init_enc(vm, c, {})            # 游戏在 BP_Logic_C.LoadAllStaticCards 里对每张静态卡 InitializeEncryption
        cache[name] = c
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
# 反汇编（2026-11-26）：返回 GameState +0x338，类默认对象里是 24（回合开始自然增长到 BP_Logic_C.MaxKreditsConst = 12 为止，效果最多到 24）
N.reg("kardsGameState.getMaxPossibleKredits")(lambda vm, o, p: _ret_first_out(p, _gs(o).get("_max_kredits", 24)))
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
    # 只有配置子系统有对象（World.set_server_config）；日志等子系统：上下文为空，调用跳过
    cls = _args(p)[0] if p else None
    nm = getattr(cls, "name", cls)
    return _ret(p, vm.refs.get("config") if nm == "ConfigSubsystem" else None)


def _config_get(vm, o, p, conv):
    """ConfigSubsystem.Get*(FieldName, out Value) -> bool：服务器配置（Reader::sim_config_json 导出的 JSON 顶层）里取值"""
    a = _args(p)
    cfg = o.props.get("config") if o is not None else None
    v = cfg.get(a[0]) if isinstance(cfg, dict) else None
    out = conv(v)
    ok = out is not None
    if ok:
        p[list(p)[1]] = out
    return _ret(p, ok)


def _as_bool(v):
    # FJsonValue::TryGetBool：布尔原样、数字非 0、字符串按 FString::ToBool（"true" / "yes" / "on" / 非 0 数字）
    if isinstance(v, bool):
        return v
    if isinstance(v, (int, float)):
        return v != 0
    if isinstance(v, str):
        s = v.strip().lower()
        return s in ("true", "yes", "on") or (s.lstrip("-").replace(".", "", 1).isdigit() and float(s) != 0)
    return None


def _as_str(v):
    if isinstance(v, bool):
        return "true" if v else "false"
    if isinstance(v, float) and v.is_integer():
        return str(int(v))
    return None if v is None or isinstance(v, (dict, list)) else str(v)


def _as_num(v):
    if isinstance(v, bool):
        return None
    if isinstance(v, (int, float)):
        return v
    try:
        return float(v)
    except (TypeError, ValueError):
        return None


@N.reg("ConfigSubsystem.GetBool")
def _cfg_bool(vm, o, p): return _config_get(vm, o, p, _as_bool)

@N.reg("ConfigSubsystem.GetString")
def _cfg_str(vm, o, p): return _config_get(vm, o, p, _as_str)

@N.reg("ConfigSubsystem.GetFloat")
def _cfg_float(vm, o, p): return _config_get(vm, o, p, lambda v: None if _as_num(v) is None else float(_as_num(v)))

@N.reg("ConfigSubsystem.GetInt")
def _cfg_int(vm, o, p): return _config_get(vm, o, p, lambda v: None if _as_num(v) is None else int(_as_num(v)))


def datetime_ticks(s):
    """FDateTime::Parse：年 月 日 时 分 秒 [毫秒]，分隔符 . - : 空格 T 均可（"2026.06.11-08.00.00" / "2023-10-01 00:00:00"）→ Ticks；不合格式返回 None"""
    import datetime
    import re
    parts = [x for x in re.split(r"[.\-: T]", (s or "").strip()) if x]
    if len(parts) not in (6, 7) or not all(x.isdigit() for x in parts):
        return None
    y, mo, d, h, mi, se = (int(x) for x in parts[:6])
    ms = int(parts[6]) if len(parts) == 7 else 0
    try:
        delta = datetime.datetime(y, mo, d, h, mi, se) - datetime.datetime(1, 1, 1)
    except ValueError:
        return None
    return delta.days * 864_000_000_000 + delta.seconds * 10_000_000 + ms * 10_000


@N.reg("KismetMathLibrary.DateTimeFromString")
def _dt_from_str(vm, o, p):
    t = datetime_ticks(_args(p)[0])
    if t is not None:
        p[list(p)[1]] = {"Ticks": t}
    return _ret(p, t is not None)


@N.reg("FunctionLibrary.ConvertCardSetEnumToSnakeCase")
def _set_snake(vm, o, p):
    # 反汇编（2026-11-26）：枚举项名逐字符，i > 0 且（当前是大写、前一个不是大写）时先加 '_'，再转小写；
    # 另有一个判定（推测是数字）也会先加 '_'，系列名里没有数字，没核实
    v = _args(p)[0]
    name = v if isinstance(v, str) else vm.prog.enums.get("ECardSetEnum", {}).get(v, "")
    out = []
    for i, c in enumerate(name):
        if i > 0 and (c.isdigit() or (c.isupper() and not name[i - 1].isupper())):
            out.append("_")
        out.append(c.lower() if "A" <= c <= "Z" else c)
    return _ret(p, "".join(out))


@N.reg("KismetSystemLibrary.IsValidInterface")
def _valid_iface(vm, o, p):
    return _ret(p, _args(p)[0] is not None)


@N.reg("DataTableFunctionLibrary.GetDataTableRowFromName")
def _dt_row(vm, o, p):
    return _ret(p, False)                 # 卡图等数据表：没导出，按“没找到”处理



# ---------------------------------------------------------------- 枚举名（GetEnumeratorUserFriendlyName；子动作里的 "side": "left" 就靠它）
# 值来自 --diag-enums（docs/MAINTENANCE.md 第 3 节）。TODO：改成由 --dump-sim-data 导出全部枚举
ENUM_NAMES = {
    "ESideEnum": ["NotAvailable", "left", "right"],
    "ECardLocationEnum": ["NotAvailable", "Deck_Left", "Deck_Right", "Hand_Left", "Hand_Right", "Board_HQLeft", "Board_HQRight",
                          "Board_Frontline", "Discard", "Deck"],
    "ETypeEnum": ["NotAvailable", "location", "order", "tank", "fighter", "bomber", "infantry", "artillery", "antiair", "antitank",
                  "tankdestroyer", "gotcha", "wildcard"],
    "EFactionEnum": ["NotAvailable", "Germany", "Britain", "Japan", "Soviet", "USA", "France", "Italy", "Poland", "Finland", "Anzac",
                     "Allies", "Neutral"],
}


def _enum_of(e):
    s = getattr(e, "sym", None) or ""
    return s.rsplit(".", 1)[-1]


@N.reg("KismetNodeHelperLibrary.GetEnumeratorUserFriendlyName", "KismetNodeHelperLibrary.GetEnumeratorName")
def _enum_name(vm, o, p):
    a = _args(p)
    names = vm.prog.enums.get(_enum_of(a[0])) or dict(enumerate(ENUM_NAMES.get(_enum_of(a[0]), [])))
    i = a[1] if len(a) > 1 else 0
    v = names.get(i, "") if names else ""
    if v == "" and names is None:
        vm.missing["enum:" + _enum_of(a[0])] = vm.missing.get("enum:" + _enum_of(a[0]), 0) + 1
    return _ret(p, v)


@N.reg("KismetMathLibrary.BooleanNOR")
def _bnor(vm, o, p):
    a = _args(p)
    return _ret(p, not (a[0] or a[1]))


@N.reg("KismetStringLibrary.RightChop")
def _rchop(vm, o, p):
    a = _args(p)
    return _ret(p, (a[0] or "")[a[1]:])


@N.reg("KismetStringLibrary.LeftChop")
def _lchop(vm, o, p):
    a = _args(p)
    return _ret(p, (a[0] or "")[:-a[1]] if a[1] else (a[0] or ""))


@N.reg("BlueprintSetLibrary.Set_Clear")
def _sclr(vm, o, p):
    p[list(p)[0]] = USet()


@N.reg("MatchControllerV2.IsReconnectMatch")
def _reconnect(vm, o, p):
    for k in list(p):
        p[k] = False
    return None


@N.reg("KismetSystemLibrary.K2_ClearAndInvalidateTimerHandle", "KismetSystemLibrary.K2_ClearTimerHandle",
       "KismetSystemLibrary.K2_SetTimer", "KismetSystemLibrary.K2_SetTimerDelegate")
def _timer(vm, o, p):
    return None                           # 计时器只管界面与超时，模拟器里不需要


@N.reg("BaseCardObject.CreateCopy")
def _create_copy(vm, o, p):
    """复制卡牌对象（快照用）：同类新对象，属性逐个按值拷贝；不进世界（不会被 GetAllActorsOfClass 等找到）"""
    from .vm import vcopy
    if not isinstance(o, UObj):
        return _ret_first_out(p, None)
    c = UObj(o.cls, o.name + "_copy")
    c.props = {k: vcopy(v) for k, v in o.props.items()}
    return _ret_first_out(p, c)



# ---------------------------------------------------------------- CombatHelperFunctions（反汇编：按 side 返回固定牌区 / 转发 GameState）
def _by_side(m):
    def run(vm, o, p):
        return _ret(p, m.get(_args(p)[0], 0))
    return run


N.reg("CombatHelperFunctions.GetSupportLineBySide")(_by_side({1: 5, 2: 6}))
N.reg("CombatHelperFunctions.GetHandLocationBySide")(_by_side({1: 3, 2: 4}))
N.reg("CombatHelperFunctions.GetDeckLocationBySide")(_by_side({1: 1, 2: 2}))
N.reg("CombatHelperFunctions.GetClientSide")(lambda vm, o, p: _ret(p, _gs(vm.refs.get("gamestate")).get("_client_side", 0)))
N.reg("CombatHelperFunctions.GetOpponentSide")(lambda vm, o, p: _ret(p, _gs(vm.refs.get("gamestate")).get("_opponent_side", 0)))
N.reg("CombatHelperFunctions.GetPlayingSide")(lambda vm, o, p: _ret(p, _gs(vm.refs.get("gamestate")).get("_playing_side", 0)))
N.reg("CombatHelperFunctions.GetClientSideHandLocation")(
    lambda vm, o, p: _ret(p, {1: 3, 2: 4}.get(_gs(vm.refs.get("gamestate")).get("_client_side", 0), 0)))
N.reg("CombatHelperFunctions.GetOpponentSideHandLocation")(
    lambda vm, o, p: _ret(p, {1: 3, 2: 4}.get(_gs(vm.refs.get("gamestate")).get("_opponent_side", 0), 0)))


@N.reg("CombatHelperFunctions.IsClientPlaying")
def _chf_client_playing(vm, o, p):
    g = _gs(vm.refs.get("gamestate")); c, s = g.get("_client_side", 0), g.get("_playing_side", 0)
    return _ret(p, c != 0 and c == s)


@N.reg("MatchControllerV2.GetClientSideInfo")
def _client_info(vm, o, p):
    info = vm.struct_default("PlayerMatchData") or {}
    info["side"] = _gs(vm.refs.get("gamestate")).get("_client_side", 0)
    p[list(p)[0]] = info


# ---------------------------------------------------------------- BlueprintJsonLibrary（卡牌自定义计数 customJson）
# JSON 对象 = dict，JSON 值 = Python 值（int / float / bool / str / list / dict / None）。EJson 类型枚举的取值没实测，
# JsonHasTypedField 只看字段在不在（推测）。
def _jobj(v):
    return v if isinstance(v, dict) else {}


N.reg("BlueprintJsonLibrary.JsonMake")(lambda vm, o, p: _ret(p, {}))
N.reg("BlueprintJsonLibrary.JsonHasField")(lambda vm, o, p: _ret(p, _args(p)[1] in _jobj(_args(p)[0])))
N.reg("BlueprintJsonLibrary.JsonHasTypedField")(lambda vm, o, p: _ret(p, _args(p)[1] in _jobj(_args(p)[0])))
N.reg("BlueprintJsonLibrary.Conv_JsonObjectToJsonValue")(lambda vm, o, p: _ret(p, _jobj(_args(p)[0]).get(_args(p)[1])))
N.reg("BlueprintJsonLibrary.JsonIsNull")(lambda vm, o, p: _ret(p, _args(p)[0] is None))
N.reg("BlueprintJsonLibrary.JsonMakeInt")(lambda vm, o, p: _ret(p, int(_args(p)[0] or 0)))
N.reg("BlueprintJsonLibrary.JsonMakeBool")(lambda vm, o, p: _ret(p, bool(_args(p)[0])))
N.reg("BlueprintJsonLibrary.JsonMakeString")(lambda vm, o, p: _ret(p, str(_args(p)[0] or "")))
N.reg("BlueprintJsonLibrary.JsonMakeArray")(lambda vm, o, p: _ret(p, list(_args(p)[0] or [])))


@N.reg("BlueprintJsonLibrary.JsonMakeField")
def _jfield(vm, o, p):
    a = _args(p)
    d = dict(_jobj(a[0])); d[a[1]] = a[2]
    return _ret(p, d)


@N.reg("BlueprintJsonLibrary.JsonRemoveField")
def _jrem(vm, o, p):
    a = _args(p)
    d = dict(_jobj(a[0])); d.pop(a[1], None)
    return _ret(p, d)


def _jconv(fn, dflt):
    def run(vm, o, p):
        v = _args(p)[0]
        try:
            return _ret(p, fn(v) if v is not None else dflt)
        except (TypeError, ValueError):
            return _ret(p, dflt)
    return run


N.reg("BlueprintJsonLibrary.Conv_JsonValueToInteger")(_jconv(lambda v: int(v), 0))
N.reg("BlueprintJsonLibrary.Conv_JsonValueToFloat")(_jconv(lambda v: float(v), 0.0))
N.reg("BlueprintJsonLibrary.Conv_JsonValueToBool")(_jconv(lambda v: bool(v), False))
N.reg("BlueprintJsonLibrary.Conv_JsonValueToString")(_jconv(lambda v: v if isinstance(v, str) else json.dumps(v), ""))
N.reg("BlueprintJsonLibrary.Conv_JsonValueToArray")(_jconv(lambda v: list(v) if isinstance(v, list) else [], []))
N.reg("BlueprintJsonLibrary.Conv_JsonValueToObject")(_jconv(lambda v: v if isinstance(v, dict) else {}, {}))
N.reg("BlueprintJsonLibrary.Conv_JsonObjectToString")(_jconv(lambda v: json.dumps(v, separators=(",", ":")), "{}"))


@N.reg("BlueprintJsonLibrary.Conv_StringToJsonObject")
def _s2j(vm, o, p):
    try:
        v = json.loads(_args(p)[0] or "{}")
    except ValueError:
        v = {}
    return _ret(p, v if isinstance(v, dict) else {})


@N.reg("BlueprintJsonLibrary.JsonType")
def _jtype(vm, o, p):
    v = _args(p)[0]
    # 取值顺序推测：None / Null / String / Number / Boolean / Array / Object
    t = 1 if v is None else 2 if isinstance(v, str) else 4 if isinstance(v, bool) else 3 if isinstance(v, (int, float)) \
        else 5 if isinstance(v, list) else 6
    return _ret(p, t)


# ---------------------------------------------------------------- 其余
for _lit in ("Byte", "Int", "Double", "Float", "Name", "String", "Text", "Bool"):
    N.reg("KismetSystemLibrary.MakeLiteral" + _lit)(lambda vm, o, p: _ret(p, _args(p)[0]))
N.reg("BlueprintMapLibrary.Map_IsNotEmpty")(lambda vm, o, p: _ret(p, len(_args(p)[0] or {}) > 0))
N.reg("BlueprintMapLibrary.Map_IsEmpty")(lambda vm, o, p: _ret(p, len(_args(p)[0] or {}) == 0))
N.reg("FunctionLibrary.SetStaticCampaignName")(lambda vm, o, p: None)


def _tags(o):
    tags = (_card(o).get("GameplayTags") or {}).get("GameplayTags") or []
    return [str(x.get("TagName") if isinstance(x, dict) else x) for x in tags]


@N.reg("BaseCardObject.IsWeatherCard")
def _weather(vm, o, p):
    # 反汇编：GameplayTags 里 subtype 的子标签与 {rain, sunny, storm} 求交集，非空即是天气卡
    subs = {t.split(".", 1)[1].split(".")[0] for t in _tags(o) if t.lower().startswith("subtype.")}
    return _ret_first_out(p, bool(subs & {"rain", "sunny", "storm"}))


@N.reg("BaseCardObject.HasBond")
def _bond(vm, o, p):
    # 推测（反汇编里有 "ability.bond" 标签与 customJson 的 "bond_removed"）：有该标签且没被移除
    c = _card(o)
    return _ret_first_out(p, any(t.lower() == "ability.bond" for t in _tags(o)) and "bond_removed" not in (c.get("customJson") or {}))


@N.reg("BaseCardObject.ShouldGotchaTrigger")
def _gotcha(vm, o, p):
    """反汇编（docs/SIMULATOR.md 第 1.6 节）：
    1. 触发卡是未揭示的隐蔽单位、且陷阱的 customName1 没有 canTargetCovert → 不触发；
    2. 触发 = gotchaActivated > 0、陷阱在手牌、当前行动方不是陷阱所属方；
    3. 所属方有 sideeffect.blockgotcha 副作用（cardFunction.DoesSideEffectTagExist）→ 不触发，并通知副作用已触发
       （按签名推测是 NotifySideEffectTrigger）；
    4. 任一卡（cardFunction.GetAllCards）的 customJson 有 stop_gotcha → 不触发。"""
    c = _card(o)
    trig = _args(p)[0]
    if isinstance(trig, UObj):
        t = trig.props
        if not t.get("isRevealed") and t.get("hasCovert") and not custom_has(o, "canTargetCovert"):
            return _ret_first_out(p, False)
    playing = _side_query(vm, o, "GetPlayingSide")
    ok = c.get("gotchaActivated", 0) > 0 and playing != c.get("side") and c.get("Location") in HAND_LOCS
    cf = c.get("cardFunction")
    if ok and isinstance(cf, UObj):
        tag = {"TagName": "sideeffect.blockgotcha"}
        _, outs = vm.call(cf, "DoesSideEffectTagExist", c.get("side"), tag)
        if outs and list(outs.values())[-1]:
            vm.call(cf, "NotifySideEffectTrigger", c.get("side"), tag)
            ok = False
    if ok and isinstance(cf, UObj):
        _, outs = vm.call(cf, "GetAllCards")
        for x in (list(outs.values())[-1] if outs else []) or []:
            if isinstance(x, UObj) and "stop_gotcha" in (x.props.get("customJson") or {}):
                ok = False
                break
    return _ret_first_out(p, ok)



@N.reg("BaseCardObject.getHasVeteranUpgrade")
def _has_vet(vm, o, p):
    # 反汇编：卡名 + "_vet" 有没有对应的静态卡
    nm = str(_card(o).get("Name") or "")
    return _ret_first_out(p, (nm + "_vet_C") in vm.prog.classes)


FORECAST = {"card_event_sunny1_blue_sky", "card_event_rain1_mist", "card_event_storm1_gale"}


@N.reg("BaseCardObject.IsForecastCard")
def _forecast(vm, o, p):
    return _ret_first_out(p, str(_card(o).get("Name") or "") in FORECAST)


@N.reg("BaseCardObject.UpdateExtraPlayTriggers")
def _extra_play(vm, o, p):
    # 反汇编：customJson["extra_play_triggers"] > 0 时减 1，返回是否 > 0
    j = _card(o).get("customJson")
    if not isinstance(j, dict) or "extra_play_triggers" not in j:
        return _ret_first_out(p, False)
    try:
        n = int(j["extra_play_triggers"])
    except (TypeError, ValueError):
        n = 0
    if n > 0:
        _card(o)["customJson"] = dict(j, extra_play_triggers=n - 1)
    return _ret_first_out(p, n > 0)


@N.reg("BaseCardObject.ResetCardAttributes")
def _reset_attrs(vm, o, p):
    # 推测（实现体没取到）：按静态卡恢复卡面数值与关键字，重新初始化加密字段
    st = static_card(vm, _card(o).get("Name"))
    if st is None:
        return None
    from .vm import vcopy
    keep = {"CardID", "side", "originalSide", "Location", "locationNumber", "cardFunction", "isGoldCard", "cardSeen", "isRevealed"}
    for k, v in st.props.items():
        if k not in keep and not k.startswith("_"):
            _card(o)[k] = vcopy(v)
    c = _card(o)
    c["maxAttack"], c["maxDefense"] = c.get("attack", 0), c.get("defense", 0)
    _init_enc(vm, o, p)
    return None


N.reg("BlueprintSetLibrary.Set_IsNotEmpty")(lambda vm, o, p: _ret(p, len(_args(p)[0] or ()) > 0))
N.reg("BlueprintSetLibrary.Set_IsEmpty")(lambda vm, o, p: _ret(p, len(_args(p)[0] or ()) == 0))



@N.reg("BaseCardObject.getStaticVeteranUpgrade")
def _static_vet(vm, o, p):
    # 老兵版静态卡：卡名 + "_vet"（同 getHasVeteranUpgrade）
    return _ret_first_out(p, static_card(vm, str(_card(o).get("Name") or "") + "_vet"))


@N.reg("BaseCardObject.hasActivePincerEffect")
def _pincer(vm, o, p):
    # 推测（反汇编里是 customJson 的 pincer_givers / pincer_receiver）：任一键非空
    j = _card(o).get("customJson") or {}
    return _ret_first_out(p, bool(j.get("pincer_givers")) or bool(j.get("pincer_receiver")))


@N.reg("BaseCardObject.hasActiveCountdownEffect")
def _countdown(vm, o, p):
    j = _card(o).get("customJson") or {}
    return _ret_first_out(p, bool(j.get("countdown_timer")))



# ---------------------------------------------------------------- BaseCardObject 的 BlueprintNativeEvent 默认实现（卡牌蓝图没覆盖时走这里）
# 反汇编（tools/native_disasm.py 经虚表取 _Implementation）：多数把输出清零；下面几个例外
def _event_default(first_true=False, passthrough=None):
    def run(vm, o, p, first_true=first_true, passthrough=passthrough):
        sig = vm.prog.native_sigs.get("BaseCardObject." + run.name)
        outs = [pp.name for pp in (sig.params if sig else []) if pp.flags & 0x100]
        for i, nm in enumerate(outs):
            if nm not in p:
                continue
            if passthrough and nm == passthrough[1]:
                p[nm] = p.get(passthrough[0])
            elif first_true and i == 0:
                p[nm] = True
            elif isinstance(p[nm], bool) or p[nm] is None:
                p[nm] = False if not isinstance(p[nm], str) else p[nm]
            elif isinstance(p[nm], int):
                p[nm] = 0
            elif isinstance(p[nm], list):
                p[nm] = []
        return None
    return run


_EVENTS = {
    "OnCardDealDamage_ModifyDamageDealt": dict(passthrough=("Damage", "newDamage")),
    "OnOtherCardAttackSwitchTarget": dict(passthrough=("oldDefender", "newDefender")),
    "OnBeforeOtherCardGainDefense": dict(passthrough=("defenseToAdd", "newDefenseToAdd")),
    "IsValidHandTarget": dict(first_true=True),
    "FilterCardsToScry": dict(first_true=True),
    "CanPlayFromHand": dict(first_true=True),
    "CanOtherCardBeTargetted": dict(first_true=True),
    "CanBeTargetted": dict(first_true=True),
}
for _ev in ["ShouldHighlightInHand", "OnSuppressed", "OnOtherCardDealDamageAddDamageAfterCalc", "OnOtherCardDealDamageAddDamage",
            "OnOtherCardAttackSwitchTarget", "OnOtherCardAttacks", "OnDealDamageAddDamageAfterCalc", "OnCardDealDamage_ModifyDamageDealt",
            "OnBeforeOtherCardLoseMobilize", "OnBeforeOtherCardGainDefenseAfterAdd", "OnBeforeOtherCardGainDefense",
            "OnBeforeOtherCardDeploymentTrigger", "IsValidHandTarget", "GetPlayFromHandDamage", "GetPassiveDefenseBuff",
            "GetChooseSpawnCards", "GetBeforeAttackDefenseBuff", "GetBeforeAttackDamage", "GetBeforeAttackAttackBuff",
            "FilterCardsToScry", "CanPlayFromHand", "CanOtherCardBeTargetted", "CanBeTargetted", "BlockCardFromBeingPlayedFromHand"]:
    _fn = _event_default(**_EVENTS.get(_ev, {}))
    _fn.name = _ev
    N.table["BaseCardObject." + _ev] = _fn
    N.lower[("BaseCardObject." + _ev).lower()] = _fn



# ---------------------------------------------------------------- CardLibrary：卡组代码里的两字母卡牌标识 ↔ 卡名
# 动作参数里的卡名用两字母标识（如 "bQ"）。优先用游戏里读出的完整表 app_cpp/live/deck_codes.json
# （tools/dump_deck_codes.py，含局内衍生的变体卡），没有时退回仓库的 app_cpp/data/import_ids.json（缺变体卡）
_IMPORT = None


def _import_ids():
    global _IMPORT
    if _IMPORT is None:
        import os
        base = os.path.join(os.path.dirname(__file__), "..", "..", "app_cpp")
        rev = {}
        try:
            with open(os.path.join(base, "data", "import_ids.json"), encoding="utf-8") as fp:
                rev = {v: k for k, v in json.load(fp).items()}
        except OSError:
            pass
        try:
            with open(os.path.join(base, "live", "deck_codes.json"), encoding="utf-8") as fp:
                rev.update(json.load(fp))
        except OSError:
            pass
        _IMPORT = ({v: k for k, v in rev.items()}, rev)
    return _IMPORT


@N.reg("CardLibrary.TryGetCardTypeFromDeckCode")
def _code2card(vm, o, p):
    a = _args(p)
    name = _import_ids()[1].get(a[0])
    ks = list(p)
    if len(ks) > 1:
        p[ks[1]] = name or ""
    return _ret(p, name is not None)


@N.reg("CardLibrary.TryGetDeckCodeFromCardType")
def _card2code(vm, o, p):
    a = _args(p)
    code = _import_ids()[0].get(a[0])
    ks = list(p)
    if len(ks) > 1:
        p[ks[1]] = code or ""
    return _ret(p, code is not None)



@N.reg("KismetMathLibrary.MinOfIntArray", "KismetMathLibrary.MaxOfIntArray")
def _minmax_arr(vm, o, p):
    a = list(_args(p)[0] or [])
    ks = list(p)
    is_max = "IndexOfMaxValue" in p or "MaxValue" in p
    if not a:
        p[ks[1]], p[ks[2]] = -1, 0
        return None
    v = max(a) if is_max else min(a)
    p[ks[1]], p[ks[2]] = a.index(v), v          # UE：取第一个最值的下标
    return None


@N.reg("KismetNodeHelperLibrary.GetValidValue")
def _valid_enum(vm, o, p):
    a = _args(p)
    names = vm.prog.enums.get(_enum_of(a[0])) or {}
    v = a[1]
    return _ret(p, v if not names or v in names else 0)


@N.reg("FunctionLibrary.GetOrSpawnActor")
def _get_or_spawn(vm, o, p):
    # 世界里已有该类的对象就返回它；没有就返回空（多是棋盘、特效等界面对象，调用会因上下文为空而跳过）
    cls = _args(p)[1] if len(p) > 1 else None
    nm = getattr(cls, "name", None)
    hit = vm.actors_of(nm) if nm else ()
    hit = hit[0] if hit else None
    if hit is None and nm:
        vm.missing["spawn:" + nm] = vm.missing.get("spawn:" + nm, 0) + 1
    return _ret(p, hit)


N.reg("FunctionLibrary.IsSimulatingInEditor")(lambda vm, o, p: _ret(p, False))
N.reg("MatchControllerV2.EndMatch")(lambda vm, o, p: None)
N.reg("FunctionLibrary.GetStaticText")(lambda vm, o, p: _ret_first_out(p, ""))


@N.reg("BaseCardObject.SetExtraPlayTriggers")
def _set_extra(vm, o, p):
    # 反汇编里写 customJson["extra_play_triggers"]（同 UpdateExtraPlayTriggers 的键）
    j = _card(o).get("customJson")
    if j is None or isinstance(j, dict):     # 写时复制：建新字典写回（虚拟机里容器共享，见 VM 类说明）
        _card(o)["customJson"] = dict(j or {}, extra_play_triggers=int(_args(p)[0] or 0))



@N.reg("GameplayStatics.GetGameInstance")
def _getgi(vm, o, p):
    return _ret(p, vm.refs.get("gameinstance"))


@N.reg("KardsGameInstance2.AddStaticCard")
def _add_static(vm, o, p):
    return None                           # 游戏实例里另存一份静态卡表；模拟器用 BP_Logic_C.StaticCards



@N.reg("FunctionLibrary.SortCardsByName")
def _sort_by_name(vm, o, p):
    # 反汇编：Algo::IntroSort，比较对象 +0x50（Name）的 FName::Compare（不区分大小写的字典序）；卡名唯一，结果与算法无关
    ks = list(p)
    arr = list(p[ks[0]] or [])
    arr.sort(key=lambda c: str(c.props.get("Name") if isinstance(c, UObj) else "").lower())
    p[ks[0]] = arr


# ---------------------------------------------------------------- 2026-11-26 补齐（B-054 M2，反汇编见 docs/SIMULATOR.md 1.6 节）
def _tagname(t):
    return str(t.get("TagName") if isinstance(t, dict) else t or "None")


@N.reg("FunctionLibrary.SortCardsByLocationNumber")
def _sort_locnum(vm, o, p):
    # 原地排序（Algo::Sort，按 locationNumber 升序；小数组是插入排序，等价于稳定排序）
    ks = list(p)
    arr = list(p[ks[0]] or [])
    arr.sort(key=lambda c: c.props.get("locationNumber", 0) if isinstance(c, UObj) else 0)
    p[ks[0]] = arr


@N.reg("FunctionLibrary.GetFactionEnum")
def _faction_enum(vm, o, p):
    # UEnum::GetValueByName（不区分大小写，可带 EFactionEnum:: 前缀）；没有这个名字时为 0
    nm = str(_args(p)[0] or "").split("::")[-1].lower()
    for v, it in (vm.prog.enums.get("EFactionEnum") or {}).items():
        if it.lower() == nm:
            return _ret(p, v)
    return _ret(p, 0)


def _static_field(field, dflt=0):
    def run(vm, o, p):
        c = static_card(vm, _args(p)[0])
        return _ret_first_out(p, c.props.get(field, dflt) if c else dflt)
    return run


for _fn, _fd in [("GetStaticCardSet", "cardSet"), ("GetStaticFaction", "faction"), ("GetStaticType", "Type"), ("GetStaticRarity", "rarity"),
                 ("GetStaticAttack", "attack"), ("GetStaticDefense", "defense"), ("GetStaticExileFaction", "exileNation"),
                 ("GetStaticCipher", "cipher"), ("GetStaticOperationCost", "operationCost"), ("GetStaticHeavyArmor", "heavyArmor"),
                 ("GetStaticHasGuard", "hasGuard"), ("GetStaticHasBlitz", "hasBlitz"), ("GetStaticHasAmbush", "hasAmbush"),
                 ("GetStaticHasAlpine", "hasAlpine"), ("GetStaticHasFury", "hasFury"), ("GetStaticHasSmokescreen", "hasSmokescreen"),
                 ("GetStaticHasMobilize", "hasMobilize")]:
    N.reg("FunctionLibrary." + _fn)(_static_field(_fd, False if _fd.startswith("has") else 0))


@N.reg("FunctionLibrary.StaticCardExists")
def _static_exists(vm, o, p):
    return _ret(p, static_card(vm, _args(p)[0]) is not None)


@N.reg("FunctionLibrary.HasSubstring")
def _has_sub(vm, o, p):
    a = _args(p)
    s, sub = str(a[0] or ""), str(a[1] or "")
    cs = len(a) > 2 and a[2] == 0                 # ESearchCase::CaseSensitive = 0
    return _ret(p, (sub in s) if cs else (sub.lower() in s.lower()))


@N.reg("BaseCardObject.CopyData")
def _copy_data(vm, o, p):
    # 反汇编：除对象本身外几乎全部字段（含加密的攻防 / 费用、效果列表、customJson、CardID、牌区）逐项拷到 toCard
    dst = _args(p)[0]
    if not isinstance(dst, UObj) or not isinstance(o, UObj):
        return None
    for k, v in o.props.items():
        if k in ("UberGraphFrame",):
            continue
        if k in dst.props or k.startswith("_"):
            dst.props[k] = vcopy(v)
    return None


# 阵营效果（GameState.GetSideEffectHolderBySide 给出的持有者；只有 C6N 彩云用到 sideeffect.blockgotcha）：
# 效果数组 +0x5d0（{tag, instigator, type, count, id}），标签集合 +0x5e0
@N.reg("BaseCardObject.ApplyGameplayEffect")
def _apply_effect(vm, o, p):
    e = _args(p)[0] if p else None
    if not isinstance(e, dict) or not isinstance(o, UObj):
        return None
    tag = _tagname(next((v for k, v in e.items() if "tag" in k.lower()), None))
    if tag == "None":
        return None
    vals = list(e.values())
    if len(vals) > 3 and vals[2] == 2 and (vals[3] or 0) <= 0:
        return None
    fx = o.props.setdefault("_effects", [])
    o.props["_effect_next"] = o.props.get("_effect_next", 0) + 1
    fx.append(dict(e, _tag=tag))
    o.props.setdefault("_effect_tags", set()).add(tag)
    return None


@N.reg("BaseCardObject.DoesEffectTagExist")
def _effect_exists(vm, o, p):
    tag = _tagname(_args(p)[0])
    return _ret(p, isinstance(o, UObj) and tag in (o.props.get("_effect_tags") or set()))


@N.reg("BaseCardObject.RemoveGameplayEffectByInstigator")
def _remove_effect(vm, o, p):
    a = _args(p)
    tag, inst = _tagname(a[0]), a[1]
    if inst is None or not isinstance(o, UObj):
        return None
    fx = [e for e in o.props.get("_effects") or [] if not (e.get("_tag") == tag and e.get("InstigatorCard") is inst)]
    o.props["_effects"] = fx
    o.props["_effect_tags"] = {e["_tag"] for e in fx}
    return None


# ---------------------------------------------------------------- GameplayTag 库（标签是 {TagName}；容器是 {GameplayTags: [...]}）
def _tag_list(c):
    if isinstance(c, dict):
        c = c.get("GameplayTags", [])
    return [_tagname(x) for x in c or []]


def _tag_matches(a, b, exact=False):
    a, b = a.lower(), b.lower()
    return a == b or (not exact and a.startswith(b + "."))


@N.reg("BlueprintGameplayTagLibrary.MakeGameplayTagContainerFromArray")
def _tag_cont(vm, o, p):
    return _ret(p, {"GameplayTags": [{"TagName": t} for t in _tag_list(_args(p)[0])], "ParentTags": []})


@N.reg("BlueprintGameplayTagLibrary.HasAnyTags")
def _tag_any(vm, o, p):
    # UE：TagContainer.HasAny(OtherContainer) / HasAnyExact；容器里的标签匹配另一个容器标签的父标签也算
    a = _args(p)
    have, want, exact = _tag_list(a[0]), _tag_list(a[1]), bool(a[2]) if len(a) > 2 else False
    return _ret(p, any(_tag_matches(h, w, exact) for h in have for w in want))


@N.reg("BlueprintGameplayTagLibrary.MatchesTag")
def _tag_match(vm, o, p):
    a = _args(p)
    return _ret(p, _tag_matches(_tagname(a[0]), _tagname(a[1]), bool(a[2]) if len(a) > 2 else False))


@N.reg("BlueprintGameplayTagLibrary.IsGameplayTagValid")
def _tag_valid(vm, o, p):
    return _ret(p, _tagname(_args(p)[0]) not in ("None", ""))


@N.reg("BlueprintGameplayTagLibrary.GetTagName")
def _tag_name(vm, o, p):
    return _ret(p, _tagname(_args(p)[0]))


@N.reg("BlueprintGameplayTagLibrary.RemoveGameplayTag")
def _tag_remove(vm, o, p):
    ks = list(p)
    c = p[ks[0]] if isinstance(p[ks[0]], dict) else {"GameplayTags": list(p[ks[0]] or [])}
    t = _tagname(p[ks[1]]).lower()
    before = c.get("GameplayTags") or []
    after = [x for x in before if _tagname(x).lower() != t]
    p[ks[0]] = dict(c, GameplayTags=after)
    return _ret(p, len(after) != len(before))


@N.reg("BlueprintGameplayTagLibrary.AddGameplayTag")
def _tag_add(vm, o, p):
    ks = list(p)
    c = p[ks[0]] if isinstance(p[ks[0]], dict) else {"GameplayTags": list(p[ks[0]] or [])}
    t = p[ks[1]]
    tags = list(c.get("GameplayTags") or [])
    if _tagname(t).lower() not in {_tagname(x).lower() for x in tags}:
        tags.append(t if isinstance(t, dict) else {"TagName": t})
    p[ks[0]] = dict(c, GameplayTags=tags)


# ---------------------------------------------------------------- 引擎通用库的零散函数
@N.reg("KismetNodeHelperLibrary.GetEnumeratorValueFromIndex")
def _enum_value_at(vm, o, p):
    # UEnum::GetValueByIndex：按枚举项的定义顺序；越界为 INDEX_NONE（转 uint8 = 255）
    a = _args(p)
    vals = list((vm.prog.enums.get(_enum_of(a[0])) or {}).keys())
    i = a[1] if len(a) > 1 else 0
    return _ret(p, vals[i] & 0xFF if 0 <= i < len(vals) else 255)


@N.reg("BlueprintSetLibrary.Set_Remove")
def _set_remove(vm, o, p):
    ks = list(p); s = USet(p[ks[0]] or ()); ok = p[ks[1]] in s; s.discard(p[ks[1]]); p[ks[0]] = s
    return _ret(p, ok)


@N.reg("BlueprintSetLibrary.Set_RemoveItems")
def _set_remove_items(vm, o, p):
    ks = list(p); s = USet(p[ks[0]] or ()); s.difference_update(p[ks[1]] or ()); p[ks[0]] = s


@N.reg("BlueprintSetLibrary.Set_AddItems")
def _set_add_items(vm, o, p):
    ks = list(p); s = USet(p[ks[0]] or ()); s.update(p[ks[1]] or ()); p[ks[0]] = s


@N.reg("KismetMathLibrary.FMod")
def _fmod(vm, o, p):
    # UE：FMod(Dividend, Divisor, out Remainder) 返回整数商
    ks = list(p); a, b = float(p[ks[0]] or 0), float(p[ks[1]] or 0)
    if b == 0:
        if len(ks) > 2:
            p[ks[2]] = 0.0
        return _ret(p, 0)
    q = int(a / b)
    if len(ks) > 2:
        p[ks[2]] = math.fmod(a, b)
    return _ret(p, q)


@N.reg("KismetMathLibrary.MultiplyMultiply_FloatFloat")
def _powf(vm, o, p):
    a = _args(p)
    try:
        return _ret(p, float(a[0]) ** float(a[1]))
    except (OverflowError, ValueError, ZeroDivisionError):
        return _ret(p, 0.0)


@N.reg("KismetTextLibrary.GetEmptyText")
def _empty_text(vm, o, p):
    return _ret(p, "")


@N.reg("KismetStringLibrary.GetSubstring")
def _substr(vm, o, p):
    a = _args(p); s = str(a[0] or ""); i = max(0, a[1] or 0); n = max(0, a[2] if len(a) > 2 else len(s))
    return _ret(p, s[i:i + n])


@N.reg("KismetStringLibrary.IsNumeric")
def _isnum(vm, o, p):
    s = str(_args(p)[0] or "")
    return _ret(p, bool(re.match(r"^[+-]?(\d+\.?\d*|\.\d+)$", s)))


@N.reg("KismetStringLibrary.ReplaceInline")
def _rep_inline(vm, o, p):
    ks = list(p); s = str(p[ks[0]] or ""); a, b = str(p[ks[1]] or ""), str(p[ks[2]] or "")
    cs = len(ks) > 3 and p[ks[3]] == 0
    if not a:
        return _ret(p, 0)
    if cs:
        n = s.count(a); s = s.replace(a, b)
    else:
        n = len(re.findall(re.escape(a), s, re.I)); s = re.sub(re.escape(a), lambda m: b, s, flags=re.I)
    p[ks[0]] = s
    return _ret(p, n)


@N.reg("KismetMathLibrary.BreakVector", "KismetMathLibrary.BreakVector2D")
def _break_vec(vm, o, p):
    ks = list(p); v = p[ks[0]] if isinstance(p[ks[0]], dict) else {}
    for k, axis in zip(ks[1:], ("X", "Y", "Z")):
        p[k] = v.get(axis, 0.0)


@N.reg("KismetMathLibrary.MakeVector2D")
def _make_vec2(vm, o, p):
    a = _args(p); return _ret(p, {"X": a[0], "Y": a[1]})


# 平台 / 编辑器 / 存档 / 统计：离线对局里恒为假或空
for _k in ("FunctionLibrary.IsEditor", "FunctionLibrary.isConsole", "FunctionLibrary.isMobile", "FunctionLibrary.isDesktop",
           "FunctionLibrary.IsTearingDown", "GameplayStatics.DoesSaveGameExist", "MatchControllerV2.isAIMatch",
           "MatchControllerV2.isDraftMatch", "MatchControllerV2.inMatch", "MatchControllerV2.isFindMatchInProgress",
           "MatchControllerV2.waitingForOpponentToStartTurn", "Widget.IsVisible", "Widget.IsInViewport", "CheckBox.IsChecked",
           "PlayerController.IsInputKeyDown", "FunctionLibrary.IsWidgetOfClassInViewport", "Actor.ActorHasTag"):
    N.reg(_k)(lambda vm, o, p: _ret_first_out(p, False))
for _k in ("GameplayStatics.CreateSaveGameObject", "GameplayStatics.LoadGameFromSlot", "GameplayStatics.SaveGameToSlot",
           "FunctionLibrary.BranchOnProviderWithEditorTestSupport", "FunctionLibrary.BranchOnPlatformType", "FunctionLibrary.BranchOnConfiguration",
           "KismetSystemLibrary.GetBuildConfiguration", "MatchControllerV2.SetIsReconecting", "MatchControllerV2.AddActionWithSub",
           "MatchControllerV2.AddActionWithSubAndState", "KardsSession.NotificationContextToJson", "WidgetBlueprintLibrary.GetAllWidgetsOfClass",
           "WidgetBlueprintLibrary.Create", "?.RemoveFromParent", "UserWidget.AddToViewport", "KismetSystemLibrary.StackTrace",
           "FunctionLibrary.RemoveAllWidgetsOfClass", "FunctionLibrary.GetFirstWidgetOfClass", "FunctionLibrary.GetOrCreateWidget"):
    N.reg(_k)(lambda vm, o, p: None)
N.noop.update({"RemoveFromParent", "RefreshEndTurnButton"})


@N.reg("MatchControllerV2.GetActiveSide")
def _mc_active(vm, o, p):
    gs = vm.refs.get("gamestate")
    return _ret_first_out(p, _gs(gs).get("_playing_side", 0) if isinstance(gs, UObj) else 0)


@N.reg("MatchControllerV2.GetCurrentActionID")
def _mc_action_id(vm, o, p):
    return _ret_first_out(p, getattr(vm, "action_id", 0))
