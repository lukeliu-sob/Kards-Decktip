"""重放：按研究记录（live/simtrace/<match_id>.jsonl）逐条喂动作，与记录的局面比对。处理路径见 docs/SIMULATOR.md 第 1.7 节。

研究记录含隐藏信息（对方手牌、牌库顺序、随机流种子），只在本地离线用。
"""
import json

from .rng import steps_between
from .vm import UObj
from .world import World

# 全名 → (我方：本地执行函数, 对方：接收函数, 接收函数除了 (参数, 子动作) 之外的尾参数)
DISPATCH = {
    "XStartOfGame": ("OpponentActionsStartGame", "ReceiveActionXActionStartOfGame", (False,)),
    "XActionStartOfTurn": ("OpponentActionsStartTurn", "ReceiveActionXActionStartOfTurn", (False,)),
    "XActionEndOfTurn": ("OpponentActionsEndTurn", "ReceiveActionXActionEndOfTurn", (True, False)),
    "XActionPlayCardFromHand": ("OpponentActionsPlayCard", "ReceiveActionXActionPlayCardFromHand", (False,)),
    "XActionAttackCard": ("OpponentActionsAttackCard", "ReceiveActionXActionAttackCard", (False,)),
    "XActionMoveCardToLine": ("OpponentActionsMoveCardToLine", "ReceiveActionXActionMoveCardToLine", (False,)),
    "XActionHandTargetSelected": ("OpponentActionsHandTargetSelected", "ReceiveActionXActionHandTargetSelected", (False,)),
    "XActionCardToDrawSelected": ("OpponentActionsCardToDrawSelected", "Receive Action XAction Card to Draw Selected", (False,)),
}
LOC_ZONE = {1: 1, 2: 1, 9: 1, 3: 0, 4: 0, 5: 2, 6: 2, 7: 4, 8: 3}     # ECardLocationEnum → 研究记录牌区下标


class Replayer:
    def __init__(self, prog, trace_path):
        with open(trace_path, encoding="utf-8") as fp:
            self.ev = [json.loads(ln) for ln in fp]
        self.head = next(e for e in self.ev if e["ev"] == "header")
        self.match_id = self.head["match_id"]
        # 起点：第一条真实动作（XStartOfGame 之后那条）之前的最后一条局面。研究记录的第一条局面可能在调度换牌之前，
        # 而调度不进动作流（MAINTENANCE.md“对局动作流”）
        acts = [i for i, e in enumerate(self.ev) if e["ev"] == "action"]
        first_real = next((i for i in acts if self.ev[i]["a"]["type"] != "XStartOfGame"), len(self.ev))
        self.start = max((i for i in range(first_real) if self.ev[i]["ev"] == "state"), default=None)
        self.w = World(prog, self.match_id, 1 if self.head["local_side"] == 0 else 2)
        self.vm = self.w.vm
        self.cards = self.w.load_state(self.ev[self.start])
        self.om = self.w.o["onlinematch"]
        self.vm.call(self.om, "XActionNamesGenerateCompactMap")
        f = self.om.cls.funcs["OpponentActionsPlayCard"]
        av = next(p for p in f.params if p.name == "ActionData").inner()
        self.av_fields = [p.name for p in self.vm.prog.structs.get(av.struct_name(), [])]
        f2 = self.om.cls.funcs["ReceiveActionXActionPlayCardFromHand"]
        sa = next(p for p in f2.params if p.name == "subActions").inner()
        self.sa_fields = [p.name for p in self.vm.prog.structs.get(sa.struct_name(), [])]

    # ---------------------------------------------------------------- 动作
    def _values(self, kvs):
        out = []
        for name, value, text in kvs:
            d = self.vm.struct_default(None) or {}
            for fld, v in zip(self.av_fields, (name, value, text)):
                d[fld] = v
            out.append(d)
        return out

    def full_name(self, t):
        _, outs = self.vm.call(self.om, "XActionNameCompactToFull", t)
        return next(iter(outs.values()), t) or t

    def apply(self, a):
        """喂一条动作；返回 (全名, 走的函数)。我方 = 本地生成的动作（aid == -1）"""
        name = a["type"]
        if len(name) <= 3:
            name = self.full_name(name)
        data = self._values(a["data"])
        if name == "ActionNewDeck":
            self.vm.call(self.om, "ReceiveActionNewDeck", data)
            return name, "ReceiveActionNewDeck"
        if name == "ActionEndMatch" or name not in DISPATCH:
            return name, None
        local, recv, tail = DISPATCH[name]
        self.vm.step_limit = self.vm.steps + 2_000_000          # 一条动作正常是几万步
        # ExecuteXActionsWithLocalSubActions = bUseLocalSubActions || 本地玩家的动作（第 1.7 节）
        if self.w.o["matchcontroller"].props.get("bUseLocalSubActions") or a["aid"] == -1:
            if name == "XStartOfGame":
                self.vm.call(self.om, local, data, name)
            else:
                self.vm.call(self.om, local, name, data)
            fn = local
        else:
            self.vm.call(self.om, recv, data, [], *tail)
            fn = recv
        self.vm.run_latent()
        return name, fn

    # ---------------------------------------------------------------- 比对
    def card_view(self, c):
        p = c.props
        side = p.get("side")
        return {"side": 0 if side == 1 else 1, "zone": LOC_ZONE.get(p.get("Location")), "slot": p.get("locationNumber"),
                "atk": p.get("maxAttack"), "def": p.get("maxDefense")}

    def diff_state(self, st):
        """VM 里的卡 vs 研究记录的 state：返回不一致的列表"""
        want = {}
        for si in (0, 1):
            for zi, zone in enumerate(st["zones"][si]):
                for c in zone:
                    want[c["id"]] = {"side": si, "zone": zi, "slot": c["slot"], "atk": c["atk"], "def": c["def"], "n": c["n"]}
        have = {}
        for o in self.vm.world:
            if isinstance(o, UObj) and "CardID" in o.props and o.cls.isa("BaseCardObject") and o.props.get("CardID", 0) > 0:
                have[o.props["CardID"]] = self.card_view(o)
        out = []
        for cid, w in want.items():
            h = have.get(cid)
            if h is None:
                out.append((cid, w["n"], "missing in sim", w))
                continue
            for k in ("side", "zone", "slot", "atk", "def"):
                if w[k] != h[k] and not (k in ("slot",) and w["zone"] == 1):
                    out.append((cid, w["n"], k, w[k], h[k]))
        for cid, h in have.items():
            if cid not in want and h["zone"] != 1:
                out.append((cid, "?", "extra in sim", h))
        return out

    def rng_step(self):
        return steps_between(self.match_id, self.w.cf.props["cardsRandomStream"]["Seed"])
