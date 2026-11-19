"""对局世界：规则对象（Logic / GameState / CardFunctions / OnlineMatch / MatchController）、对象互连、按局面建卡。

对象怎么互相找到、开局怎么建牌库，见 docs/SIMULATOR.md 第 1.7 节。界面类对象（棋盘、手牌显示、计时器……）不建：
蓝图里对它们的调用因为上下文为空而跳过（UE 里是 “Accessed None” 警告）。
"""
from .data import ClassInfo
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
    "gameinstance": "BP_KardsGameInstance_C",
}

# 牌区下标（研究记录 zones[side][k]，同记牌器 ZONE_*）→ ECardLocationEnum
ZONE_LOC = {0: (3, 4), 1: (1, 2), 2: (5, 6), 3: (8, 8), 4: (7, 7)}   # (left, right)


class World:
    def __init__(self, prog, match_id, local_side, player_ids=(1, 2)):
        self.vm = vm = VM(prog, N)
        self.o = {k: vm.new(cn) for k, cn in CORE.items() if cn in prog.classes}
        vm.refs.update(self.o)
        # CardLibrary 是纯原生类（导出里没有）：放一个占位对象，蓝图对它的调用（卡组代码 ↔ 卡名）走原生函数表
        if "CardLibrary" not in prog.classes:
            prog.classes["CardLibrary"] = ClassInfo("CardLibrary", {}, True, prog.sym)
        self.o["cardlibrary"] = vm.new("CardLibrary")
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
        self._load_static_cards()

    def _load_static_cards(self):
        """静态卡库：游戏开局 BP_Logic_C.LoadAllStaticCards 遍历 CardsClassList（卡名 → 卡牌类，运行时才填）建静态卡、
        按名字排序写进 GameState.AllStaticCardsSortedByName（GetAllActiveStaticCards 等候选池用）。
        这里用导出的全部 card_* 类构造 CardsClassList，再执行游戏自己的 LoadAllStaticCards"""
        lg, vm = self.o["logic"], self.vm
        ccl = {}
        for cn, c in sorted(vm.prog.classes.items()):
            if cn.startswith("card_") and cn.endswith("_C") and not c.native and "Name" in c.defaults:
                ccl[cn[:-2]] = c
        lg.props["CardsClassList"] = ccl
        strict, vm.strict = vm.strict, False
        try:
            vm.call(lg, "LoadAllStaticCards")
        finally:
            vm.strict = strict

    def _implements(self, o, iface):
        """对象的类（蓝图）实现了接口的大部分函数，就算实现了该接口（导出里没有接口实现表）"""
        ic = self.vm.prog.classes.get(iface)
        names = set(ic.funcs) if ic else set()
        if not names:
            return False
        have = set()
        for c in o.cls.chain():
            have |= set(c.funcs)
        return len(names & have) * 2 >= len(names)

    def _wire(self):
        """按属性的对象类把世界里的对象互相连上（Logic.GameStateRef、CardFunctions.CardFunctionsNotifier ……）；
        接口属性（通知器的 OnlineMatchReceiver / BP_Logic_Receiver …）连到实现了该接口的对象"""
        by_cls = {o.cls.name: o for o in self.o.values()}
        for o in self.o.values():
            for c in o.cls.chain():
                for p in c.props:
                    if p.type == "InterfaceProperty" and isinstance(p.x70, str):
                        iface = p.x70.rsplit(".", 1)[-1]
                        o.props[p.name] = next((t for t in self.o.values() if t is not o and self._implements(t, iface)), None)
                        continue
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

    @staticmethod
    def creation_order(first):
        """开局建卡顺序（= AllCardsInBattle 插入顺序，决定 GetAllCards 的遍历顺序）。反汇编 HandleStartingData：
        左方起手手牌 → 右方起手手牌 → 左方总部 → 右方总部 → 左方牌库 → 右方牌库，各按服务器给的数组顺序。
        first 取对局最早的一条局面（调度换牌之前）：手牌按位置号、牌库按记录顺序。"""
        z = first["zones"]
        order = []
        for si in (0, 1):
            order += [c["id"] for c in sorted(z[si][0], key=lambda c: c.get("slot", 0))]
        for si in (0, 1):
            order += [c["id"] for c in z[si][2]]
        order += [c["id"] for c in first["deck_l"]] + [c["id"] for c in first["deck_r"]]
        return order

    def load_state(self, st, order=None):
        """按研究记录的一条 state 建卡；回合数照抄。返回 {id: 卡牌对象}

        建卡顺序 = GameState.AllCardsInBattle 的插入顺序，它决定 GetAllCards 等的遍历顺序，进而决定随机选牌的候选顺序
        （GetRandomCard 按下标取）。order 给出开局卡的顺序（creation_order）；不在其中的（局内生成）按 id 升序排在后面。
        牌库再按记录的顺序 AddCardToDeckBySide。"""
        cards = {}
        if st.get("turn", -1) >= 0:
            self.gs.props["CurrentTurnNumberInBattle"] = st["turn"]
        todo = []
        for side_idx, side in ((0, 1), (1, 2)):
            for zone, locs in ZONE_LOC.items():
                if zone == 1:
                    continue
                for c in st["zones"][side_idx][zone]:
                    if c.get("n"):
                        todo.append((c["id"], c["n"], side, locs[side_idx], c.get("slot", 0)))
            for c in st["deck_l" if side == 1 else "deck_r"]:
                if c.get("n"):
                    todo.append((c["id"], c["n"], side, 1 if side == 1 else 2, c.get("slot", 0)))
        rank = {cid: i for i, cid in enumerate(order or [])}
        todo.sort(key=lambda t: (0, rank[t[0]]) if t[0] in rank else (1, t[0]))
        for cid, n, side, loc, slot in todo:
            obj = self.create_card(n, cid, side, loc, slot)
            if obj is not None:
                cards[cid] = obj
        for side in (1, 2):
            for c in st["deck_l" if side == 1 else "deck_r"]:
                if c.get("id") in cards:
                    self.vm.call(self.gs, "AddCardToDeckBySide", side, c["id"], False, -1)
        # 总部：游戏开局在 HandleStartingData 里 SetLocationCardBySide（GetLocationCardBySide / Left_HQ_Card_Ref 等靠它）
        for cid, obj in cards.items():
            if obj.props.get("Type") == 1 and obj.props.get("Location") in (5, 6):
                self.vm.call(self.gs, "SetLocationCardBySide", obj.props.get("side"), obj)
        return cards
