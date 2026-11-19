"""对局世界：规则对象（Logic / GameState / CardFunctions / OnlineMatch / MatchController）、对象互连、按局面建卡。

对象怎么互相找到、开局怎么建牌库，见 docs/SIMULATOR.md 第 1.7 节。界面类对象（棋盘、手牌显示、计时器……）不建：
蓝图里对它们的调用因为上下文为空而跳过（UE 里是 “Accessed None” 警告）。
"""
from .natives import N
from .vm import VM, UObj

CORE = {
    "logic": "BP_Logic_C",
    "gamestate": "BP_GameState_Battle_C",
    "cardfunctions": "BP_CardFunctions_C",
    "onlinematch": "BP_OnlineMatch_C",
    "matchcontroller": "MatchController_C",
    "notifier": "U_CardFunctionsNotifier_C",
    "playermoves": "BP_PlayerMoves_C",
}

# 牌区下标（研究记录 zones[side][k]，同记牌器 ZONE_*）→ ECardLocationEnum
ZONE_LOC = {0: (3, 4), 1: (1, 2), 2: (5, 6), 3: (8, 8), 4: (7, 7)}   # (left, right)


class World:
    def __init__(self, prog, match_id, local_side, player_ids=(1, 2)):
        self.vm = vm = VM(prog, N)
        self.o = {k: vm.new(cn) for k, cn in CORE.items() if cn in prog.classes}
        vm.refs.update(self.o)
        self._wire()
        lg, gs, mc = self.o["logic"], self.o["gamestate"], self.o["matchcontroller"]
        other = 2 if local_side == 1 else 1
        lg.props["mySide"] = local_side
        lg.props["enemySide"] = other
        lg.props["LocalPlayerSide"] = local_side
        # 线上对局里服务器配置把它打开（2026-11-19 实测为 true，类默认值是 false）：双方动作都在本地执行
        mc.props["bUseLocalSubActions"] = True
        m = mc.props.get("match")
        if isinstance(m, dict):
            m["match_id"] = match_id
            m["player_id_left"], m["player_id_right"] = player_ids
        vm.call(gs, "SetupSidesInBattle", local_side, other)
        vm.call(self.o["cardfunctions"], "SetRandomStreamByMatchID", match_id)

    def _wire(self):
        """按属性的对象类把世界里的对象互相连上（Logic.GameStateRef、CardFunctions.CardFunctionsNotifier ……）"""
        by_cls = {o.cls.name: o for o in self.o.values()}
        for o in self.o.values():
            for c in o.cls.chain():
                for p in c.props:
                    if p.type != "ObjectProperty" or not isinstance(p.x70, str):
                        continue
                    target = p.x70.rsplit(".", 1)[-1]
                    for cn, t in by_cls.items():
                        if t is not o and t.cls.isa(target):
                            o.props[p.name] = t
                            break

    @property
    def cf(self):
        return self.o["cardfunctions"]

    @property
    def gs(self):
        return self.o["gamestate"]

    def create_card(self, name, card_id, side, location, loc_num=0, gold=False):
        salvage = self.vm.struct_default("S_SalvagedCardInfo")
        _, outs = self.vm.call(self.cf, "CreateCardObject", name, card_id, side, location, loc_num, gold, salvage)
        return outs.get("cardObject")

    def load_state(self, st):
        """按研究记录的一条 state 建卡：牌库按顺序 AddCardToDeckBySide，其余牌区按位置放好；回合数照抄。返回 {id: 卡牌对象}"""
        cards = {}
        if st.get("turn", -1) >= 0:
            self.gs.props["CurrentTurnNumberInBattle"] = st["turn"]
        for side_idx, side in ((0, 1), (1, 2)):
            for zone, locs in ZONE_LOC.items():
                if zone == 1:
                    continue
                for c in st["zones"][side_idx][zone]:
                    if not c.get("n"):
                        continue
                    obj = self.create_card(c["n"], c["id"], side, locs[side_idx], c.get("slot", 0))
                    if obj is not None:
                        cards[c["id"]] = obj
            for c in st["deck_l" if side == 1 else "deck_r"]:
                if not c.get("n"):
                    continue
                obj = self.create_card(c["n"], c["id"], side, 1 if side == 1 else 2, c.get("slot", 0))
                if obj is not None:
                    cards[c["id"]] = obj
                    self.vm.call(self.gs, "AddCardToDeckBySide", side, c["id"], False, -1)
        return cards
