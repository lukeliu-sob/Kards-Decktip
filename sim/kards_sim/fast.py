"""热点蓝图函数的原生快速实现（性能，B-081）：语义与字节码逐条对应（反汇编见各函数注释），只省解释开销。

- 只收纯查询函数（不改局面、不取随机数），结果与解释执行完全相同；验证：KARDS_SIM_NO_FAST=1 关掉后
  自我对局 / 重放的动作序列与局面逐条一致（sim/tools/perf_check.py）。
- 按 Func 对象挂到 VM.fast（VM.run_bp 先查这里），子类覆盖的同名函数不受影响。
- 返回 (返回值, {输出参数名: 值})，同 VM.run_bp。容器按写时复制约定共享（见 VM 类说明），不就地修改。
"""
import os

from .vm import UObj


def _gs_all_cards(vm, gs):
    """GameState.AllCardsInBattle 的值列表（= GetAllCardInBattle）。映射被改时整体换新（写时复制），按对象身份缓存"""
    m = gs.props.get("AllCardsInBattle")
    c = vm.__dict__.get("_fast_allcards")
    if c is not None and c[0] is m:
        return c[1]
    vals = list(m.values()) if isinstance(m, dict) else []
    vm._fast_allcards = (m, vals)
    return vals


def get_all_card_in_battle(vm, gs, vals):
    # 反汇编：Map_Values(self.AllCardsInBattle) → 输出 AllCardsInBattle
    return None, {"AllCardsInBattle": _gs_all_cards(vm, gs)}


_AUTOPLAY = {"TagName": "autoplay"}


def _out(vm, obj, fn, *args):
    _, outs = vm.call(obj, fn, *args)
    return list(outs.values())[-1] if outs else None


def fetch_cards_by_location(vm, gs, vals):
    """反汇编 BP_GameState_Battle_C.FetchCardsByLocation：
    Location 0/1/2/8/9 → 空；3/4（手牌）与 >9 → 上限 9；5/6（总部区）→ 5；7（前线）→ isFrontlineLimited ? 2 : 5。
    遍历 GetAllCardInBattle：Location 相同的收进来（手牌区跳过带 autoplay 标签的）；数量 >= 上限即满，首张为 FirstCard"""
    loc = vals.get("Location", 0)
    if loc in (0, 1, 2, 8, 9):
        return None, {"QtyInLocation": 0, "IsLocationFull": False, "AllCardsInLocation": [], "FirstCard": None, "fetchedCardsIDs": []}
    if loc in (5, 6):
        mx = 5
    elif loc == 7:
        mx = 2 if _out(vm, gs, "isFrontlineLimited") else 5
    else:
        mx = 9
    hand = loc in (3, 4)
    cards, ids = [], []
    for c in _gs_all_cards(vm, gs):
        if not isinstance(c, UObj) or c.props.get("Location") != loc:
            continue
        if hand and _out(vm, c, "getHasGameplayTag", _AUTOPLAY):
            continue
        cards.append(c)
        ids.append(c.props.get("CardID"))
    n = len(cards)
    return None, {"QtyInLocation": n, "IsLocationFull": n >= mx, "AllCardsInLocation": cards,
                  "FirstCard": cards[0] if n > 0 else None, "fetchedCardsIDs": ids}


def get_all_cards_on_board(vm, cf, vals):
    """反汇编 BP_CardFunctions_C.GetAllCardsOnBoard：遍历 GameStateRef.GetAllCardInBattle，
    IsLocatedOnBoard 且（不是未揭示的隐蔽卡或 includeCovertCards）的收进来"""
    gs = cf.props.get("GameStateRef")
    if not isinstance(gs, UObj):
        return None, {"Cards": []}
    inc = vals.get("includeCovertCards")
    out = []
    for c in _gs_all_cards(vm, gs):
        if not isinstance(c, UObj):
            continue
        covert = _out(vm, c, "IsUnrevealedCovertCard")
        if _out(vm, c, "IsLocatedOnBoard") and (not covert or inc):
            out.append(c)
    return None, {"Cards": out}


def fetch_cards_by_location_sorted(vm, gs, vals):
    """反汇编 BP_GameState_Battle_C.FetchCardsByLocationSorted：Location 相同的卡按 SortCardsByLocationNumber
    （稳定升序）排好，输出 CardID 列表"""
    loc = vals.get("Location", 0)
    cards = [c for c in _gs_all_cards(vm, gs) if isinstance(c, UObj) and c.props.get("Location") == loc]
    _, outs = vm.call(gs, "SortCardsByLocationNumber", cards)
    srt = list(outs.values())[-1] if outs else cards
    return None, {"CardIDs": [c.props.get("CardID") if isinstance(c, UObj) else None for c in srt or []]}


def get_dsession(vm, util, vals):
    """反汇编 UtilityFunctions_C.GetDSession：世界里恰好一个 BP_KardsSession_C 时返回它，否则空（多个时游戏打印报错）"""
    hit = vm.actors_of("BP_KardsSession_C")
    return None, {"dSession": hit[0] if len(hit) == 1 else None}


FAST = {
    "BP_CardFunctions_C.GetAllCardsOnBoard": get_all_cards_on_board,
    "BP_GameState_Battle_C.FetchCardsByLocationSorted": fetch_cards_by_location_sorted,
    "UtilityFunctions_C.GetDSession": get_dsession,
    "BP_GameState_Battle_C.GetAllCardInBattle": get_all_card_in_battle,
    "BP_GameState_Battle_C.FetchCardsByLocation": fetch_cards_by_location,
}


def install(vm):
    """把快速实现挂到 vm.fast；KARDS_SIM_NO_FAST=1 时不挂（对照验证用）"""
    if os.environ.get("KARDS_SIM_NO_FAST"):
        return
    for key, fn in FAST.items():
        owner, name = key.split(".", 1)
        cls = vm.prog.classes.get(owner)
        f = cls.funcs.get(name) if cls is not None else None
        if f is not None:
            vm.fast[f] = fn
