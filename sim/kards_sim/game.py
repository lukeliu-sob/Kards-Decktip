"""自我对局接口（B-054 M3 的基础）：用两副卡组开局，按游戏自己的规则函数枚举合法动作，执行动作。

- 开局（Game.__init__）：每方 40 个 id（总部 + 39 张），左方总部 1、右方 41；牌库按 seed 洗（真实对局由服务器洗），
  先手起手 4 张、后手 5 张（对局记录实测），不调度。随机流按 seed 播种（同真实对局的 match_id）。
- 合法动作（legal_actions）全部取游戏的判断：出牌 BP_Logic_C.CanPlayCardFromHand，要选目标的牌
  （selectTargetOnPlayedFromHand）用 cardsCheckFunctions_C.CanSelectAsTarget，攻击 cardsCheckFunctions_C.CanAttack，
  移动按 BP_Logic_C.CanCardDoAnything 的条件（不在前线、没有 CantMove、还有行动次数、费用够、前线空或我方控制且没满）。
  这些函数以 Logic.mySide 为视角：枚举时临时切到行动方。待选状态（开发 / 预报选牌、选手牌目标）时只给对应的选择。
- 动作格式同 record.Record.to_raw（研究记录 a.data 的键位），执行走 ReplayBase.apply（本地执行路径）。
"""
import copy
import random

from .record import code_of
from .replay import ReplayBase
from .world import World, prog_memo

_FORK_MEMO = {}          # 静态卡库首个对象的 id → fork 用的 deepcopy memo（同一局的各个 fork 共用静态卡库）

HAND_LOC = {1: 3, 2: 4}
DECK_LOC = {1: 1, 2: 2}
HQ_LOC = {1: 5, 2: 6}
FRONT = 7
SUPPORT_MAX = 5           # 支援线（总部区）最多 5 张单位（含总部为 6 个位置）——推测，按 IsLocationFull 实际判断


def _kv(k, v):
    return [k, -1, str(v)]


class Rules:
    """规则查询（合法动作枚举）：只用 self.vm / self.w / self.om / sim_cards()，研究记录的 Replayer 也能借用
    （legal_for(replayer, side)）"""

    def cards_at(self, side, loc):
        return sorted((o for o in self.sim_cards().values() if o.props.get("side") == side and o.props.get("Location") == loc),
                      key=lambda o: o.props.get("locationNumber", 0))

    def front(self):
        return sorted((o for o in self.sim_cards().values() if o.props.get("Location") == FRONT),
                      key=lambda o: o.props.get("locationNumber", 0))

    def out(self, obj, fn, *args):
        """调用判断函数，取最后一个输出参数"""
        _, outs = self.vm.call(obj, fn, *args)
        return list(outs.values())[-1] if outs else None

    def kredits(self, side):
        _, outs = self.vm.call(self.w.gs, "getKreditBySide", side)
        return outs.get("outputKredit", 0)

    def hq_defense(self, side):
        hq = self.cards_at(side, HQ_LOC[side])
        hq = next((o for o in hq if o.props.get("Type") == 1), None)
        return self.out(hq, "getTotalDefense") if hq else 0

    def winner(self):
        """0 = 没结束；1 / 2 = 获胜方（对方总部防御力 <= 0）"""
        for side in (1, 2):
            if self.hq_defense(side) <= 0:
                return 3 - side
        return 0

    # ---------------------------------------------------------------- 合法动作
    def _as_side(self, side):
        lg = self.w.o["logic"]
        saved = {k: lg.props.get(k) for k in ("mySide", "enemySide", "LocalPlayerSide", "PlayState")}
        lg.props.update(mySide=side, enemySide=3 - side, LocalPlayerSide=side, PlayState=3)
        return saved

    def _pending(self):
        q = self.om.props.get("SelectCardToDrawPendingQueue") or []
        for item in q:
            vals = {v.get("Name"): v for v in item.get("Values") or []}
            if "spawnCards" in vals:
                return ("choose", vals["cardBeingPlayed"].get("Value"), vals["spawnCards"].get("Text", "").split(";"),
                        bool(vals.get("effect", {}).get("Value")))
        pend = self.om.props.get("pendingCardsSelectingHandTargets") or []
        if pend:
            return ("hand_target", pend[0], None, False)
        return None

    def legal_actions(self, side=None):
        side = side or self.active
        pend = self._pending()
        if pend and pend[0] == "choose":
            src, opts, effect = pend[1], pend[2], pend[3]
            extra = [["3", 1, ""]] if effect else []          # 效果类选择（天气牌等），同界面层 CreateAction_CardToDrawSelected_Start
            return [{"type": "XActionCardToDrawSelected", "data": [_kv("0", src), _kv("1", k), _kv("2", code_of(n))] + extra}
                    for k, n in enumerate(opts) if n]
        if pend and pend[0] == "hand_target":
            src = pend[1] if isinstance(pend[1], int) else getattr(pend[1], "props", {}).get("CardID")
            return [{"type": "XActionHandTargetSelected", "data": [_kv("0", src), _kv("1", o.props["CardID"])]}
                    for o in self.cards_at(side, HAND_LOC[side]) if o.props["CardID"] != src]
        lg = self.w.o["logic"]
        ccf = self.vm.prog.classes.get("cardsCheckFunctions_C")
        util = self.vm.new("cardsCheckFunctions_C", register=False) if ccf else None
        saved = self._as_side(side)
        acts = [{"type": "XActionEndOfTurn", "data": [_kv("side", self._lr(side)), _kv("reason", "endTurnButton")]}]
        try:
            board = [o for o in self.sim_cards().values() if o.props.get("Location") in (5, 6, 7)]
            support = self.cards_at(side, HQ_LOC[side])
            for o in self.cards_at(side, HAND_LOC[side]):
                cid = o.props["CardID"]
                if not self.out(lg, "CanPlayCardFromHand", cid):
                    continue
                is_unit = self.out(o, "IsUnit")
                slots = range(len(support) + 1) if is_unit else [0]
                targets = [0]
                if o.props.get("selectTargetOnPlayedFromHand"):
                    tg = [t.props["CardID"] for t in board if self.vm.call(util, "CanSelectAsTarget", t, o, True, lg)[1].get("can")]
                    targets = tg if tg else ([0] if is_unit else [])
                for s in slots:
                    for t in targets:
                        acts.append({"type": "XActionPlayCardFromHand", "data": [
                            _kv("0", cid), _kv("1", s), _kv("2", t), _kv("3", 0), _kv("4", code_of(o.props.get("Name")))]})
            turn = self.w.gs.props.get("CurrentTurnNumberInBattle", 1)
            kred = self.kredits(side)
            front = self.front()
            loc_cache = {}
            for o in [c for c in board if c.props.get("side") == side and self.out(c, "IsUnit")]:
                cid = o.props["CardID"]
                if not self.out(lg, "CanCardDoAnything", cid):
                    continue
                for t in board:
                    if t.props.get("side") == side:
                        continue
                    tloc = t.props.get("Location")
                    cards_loc = loc_cache.get(tloc)
                    if cards_loc is None:
                        fo = self.vm.call(self.w.gs, "FetchCardsByLocation", tloc)[1]
                        cards_loc = next((v for k, v in fo.items() if "AllCardsInLocation" in k), [])
                        loc_cache[tloc] = cards_loc
                    r = self.vm.call(util, "CanAttack", o, t, kred, turn, list(cards_loc), lg)[1]
                    if r.get("CanAttack"):
                        acts.append({"type": "XActionAttackCard", "data": [_kv("0", cid), _kv("1", t.props["CardID"]),
                                                                         _kv("2", code_of(o.props.get("Name"))), _kv("3", code_of(t.props.get("Name")))]})
                if o.props.get("Location") != FRONT and self.out(o, "HasMovementLeft") and not self.out(o, "HasCustomAbility", "CantMove") \
                        and kred >= (self.out(o, "getTotalOperationCost") or 0) \
                        and (not front or (front[0].props.get("side") == side and len(front) < SUPPORT_MAX)):
                    for s in range(len(front) + 1):
                        acts.append({"type": "XActionMoveCardToLine", "data": [_kv("0", cid), _kv("1", s), _kv("2", code_of(o.props.get("Name")))]})
        finally:
            self.w.o["logic"].props.update(saved)
        return acts


class _RulesView(Rules):
    def __init__(self, obj):
        self.vm, self.w, self.om, self.sim_cards = obj.vm, obj.w, obj.om, obj.sim_cards

    @staticmethod
    def _lr(side):
        return "left" if side == 1 else "right"


def legal_for(obj, side):
    """对任意建好世界的重放对象（Replayer / RecordReplayer / Game）枚举 side 方的合法动作"""
    return _RulesView(obj).legal_actions(side)


class Game(ReplayBase, Rules):
    def __init__(self, prog, deck_left, deck_right, seed, first=1, session=None, server_config=None):
        """deck_left / deck_right：卡名列表，第一张是总部，其余 39 张。first：先手方（1 左 / 2 右）"""
        self.w = World(prog, seed, first)
        self.vm = self.w.vm
        self.vm.strict = False
        self.w.set_session(session or prog.session, 0)
        self.w.set_server_config(server_config or prog.server_config)
        rnd = random.Random(seed)
        zones = [[[] for _ in range(8)] for _ in range(2)]
        decks = {}
        for si, (deck, base) in enumerate(((deck_left, 1), (deck_right, 41))):
            hq, rest = deck[0], list(deck[1:])
            rnd.shuffle(rest)
            ids = list(range(base + 1, base + 1 + len(rest)))
            side = si + 1
            n_hand = 4 if side == first else 5
            zones[si][2] = [{"id": base, "n": hq, "slot": 0}]
            zones[si][0] = [{"id": i, "n": n, "slot": k} for k, (i, n) in enumerate(zip(ids[:n_hand], rest[:n_hand]))]
            decks[si] = [{"id": i, "n": n, "slot": k} for k, (i, n) in enumerate(zip(ids[n_hand:], rest[n_hand:]))]
        st = {"turn": 1, "zones": zones, "deck_l": decks[0], "deck_r": decks[1]}
        self.cards = self.w.load_state(st, World.creation_order(st))
        self.setup_actions()
        self.first = first
        self.turn = 1
        self.history = []
        self._do({"type": "XActionStartOfTurn", "data": [_kv("side", self._lr(first))]})

    # ---------------------------------------------------------------- 状态
    @staticmethod
    def _lr(side):
        return "left" if side == 1 else "right"

    @property
    def active(self):
        """行动方（1 左 / 2 右）：奇数回合先手"""
        return self.first if self.turn % 2 == 1 else 3 - self.first

    # ---------------------------------------------------------------- 执行
    def _do(self, act):
        """执行时把“本地客户端”切到行动方：客户端只维护自己的单位（BP_Logic_C.DoOnStartOfTurn 只给 IsOwnedByClientSide
        的单位重置攻击 / 行动次数），自我对局相当于双方各用自己的客户端"""
        a = {"idx": len(self.history) + 1, "aid": -1, **act}
        self.vm.step_limit = self.vm.steps + 2_000_000
        side = self.active
        self.vm.call(self.w.gs, "SetupSidesInBattle", side, 3 - side)
        self.w.o["logic"].props.update(mySide=side, enemySide=3 - side, LocalPlayerSide=side)
        self.apply(a)
        self.history.append(a)

    def fork(self):
        """深拷贝一份对局（搜索 / MCTS 用）：导出数据、原生函数表与静态卡库（对局里只读）共用，不复制"""
        key = id(self.w.static_objs[0]) if self.w.static_objs else id(self.vm.prog)
        base = _FORK_MEMO.get(key)
        if base is None:
            base = _FORK_MEMO[key] = prog_memo(self.vm.prog, *self.w.static_objs)
        return copy.deepcopy(self, dict(base))

    def step(self, act):
        """执行一条动作；回合结束时自动开始下一回合。返回胜负（0 = 没结束）"""
        self._do(act)
        if act["type"] == "XActionEndOfTurn":
            self.turn += 1
            self._do({"type": "XActionStartOfTurn", "data": [_kv("side", self._lr(self.active))]})
        return self.winner()
