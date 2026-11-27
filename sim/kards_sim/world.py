"""对局世界：规则对象（Logic / GameState / CardFunctions / OnlineMatch / MatchController）、对象互连、按局面建卡。

对象怎么互相找到、开局怎么建牌库，见 docs/SIMULATOR.md 第 1.7 节。界面类对象（棋盘、手牌显示、计时器……）不建：
蓝图里对它们的调用因为上下文为空而跳过（UE 里是 “Accessed None” 警告）。
"""
from .data import ClassInfo
from .natives import N
from .vm import VM, UObj, USet

CORE = {
    "logic": "BP_Logic_C",
    "gamestate": "BP_GameState_Battle_C",
    "cardfunctions": "BP_CardFunctions_C",
    "onlinematch": "BP_OnlineMatch_C",
    "matchcontroller": "MatchController_C",
    "notifier": "U_CardFunctionsNotifier_C",
    "playermoves": "BP_PlayerMoves_C",
    "gameinstance": "BP_KardsGameInstance_C",
    "session": "BP_KardsSession_C",
}
UNIX_EPOCH_TICKS = 621355968000000000      # FDateTime：0001-01-01 起的 100ns 数

# 牌区下标（研究记录 zones[side][k]，同记牌器 ZONE_*）→ ECardLocationEnum
ZONE_LOC = {0: (3, 4), 1: (1, 2), 2: (5, 6), 3: (8, 8), 4: (7, 7)}   # (left, right)


def prog_memo(prog, *extra):
    """copy.deepcopy 的 memo：导出数据（类、函数、签名）与原生函数表是只读的，深拷贝对局时共用，不复制"""
    from .natives import N as _N
    memo = {id(prog): prog, id(_N): _N}
    for x in extra:
        memo[id(x)] = x
    for c in prog.classes.values():
        memo[id(c)] = c
        for f in c.funcs.values():
            memo[id(f)] = f
    for f in prog.native_sigs.values():
        memo[id(f)] = f
    return memo


class World:
    def __init__(self, prog, match_id, local_side, player_ids=(1, 2), static_order=None):
        self.vm = vm = VM(prog, N)
        self.o = {k: vm.new(cn) for k, cn in CORE.items() if cn in prog.classes}
        vm.refs.update(self.o)
        # CardLibrary 是纯原生类（导出里没有）：放一个占位对象，蓝图对它的调用（卡组代码 ↔ 卡名）走原生函数表
        if "CardLibrary" not in prog.classes:
            prog.classes["CardLibrary"] = ClassInfo("CardLibrary", {}, True, prog.sym)
        self.o["cardlibrary"] = vm.new("CardLibrary")
        # 服务器配置子系统（原生，导出里只有函数签名）：同样放占位对象，GetEngineSubsystem(ConfigSubsystem) 返回它
        if "ConfigSubsystem" not in prog.classes:
            prog.classes["ConfigSubsystem"] = ClassInfo("ConfigSubsystem", {}, True, prog.sym)
        self.o["config"] = vm.new("ConfigSubsystem")
        self.o["config"].props["config"] = {}
        vm.refs["config"] = self.o["config"]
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
        n0 = len(vm.world)
        self._load_static_cards(static_order)
        # 静态卡库的对象（约 2000 个）：建好后对局里只读，自我对局 fork 时共用不复制（Game.fork）
        self.static_objs = vm.world[n0:]

    def _load_static_cards(self, static_order=None):
        """静态卡库：游戏开局 BP_Logic_C.LoadAllStaticCards 遍历 CardsClassList（卡名 → 卡牌类，运行时由原生 GetKardMap 填）
        建静态卡，Map_Values(StaticCards) 写进 GameState.AllStaticCardsSortedByName（GetAllActiveStaticCards 等候选池按它遍历）。
        名字叫“按名字排序”，但 SortCardsByName 排的是 Get 出来的拷贝，存着的数组保持 CardsClassList 的顺序（B-084，
        SIMULATOR 3.4）。static_order：游戏里该数组的卡名顺序（对局记录 / 研究记录带的）；没有时按类名排（旧行为，候选顺序不对）。
        这里用导出的全部 card_* 类构造 CardsClassList，再执行游戏自己的 LoadAllStaticCards"""
        lg, vm = self.o["logic"], self.vm
        ccl = {}
        for cn, c in sorted(vm.prog.classes.items()):
            if cn.startswith("card_") and cn.endswith("_C") and not c.native and "Name" in c.defaults:
                ccl[cn[:-2]] = c
        if static_order:
            pos = {n: i for i, n in enumerate(static_order)}
            ccl = {k: ccl[k] for k in sorted(ccl, key=lambda k: (pos.get(k, len(pos)), k))}
        self.static_order_used = bool(static_order)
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

    def set_server_config(self, cfg):
        """服务器配置（Reader::sim_config_json：系列上线日期 <系列>_date、服务器开关等）。没有时为空，
        Get* 全部返回失败（isCardSetConfigActive 为假、Get Is Server Config 为假）"""
        self.o["config"].props["config"] = cfg if isinstance(cfg, dict) else {}

    def set_session(self, sess, unix_ms):
        """会话里服务器下发的卡池数据（Reader::sim_session_json 的导出）。IsCardReserved 按服务器时间取最近一次已生效的
        轮换（cards_reserve_changes），没命中才看卡面 isReserved；服务器时间 = server_time_on_logon + 游戏运行秒数，
        这里直接把 server_time_on_logon 设成对局时间（GetRealTimeSeconds 取 0）。禁用卡（cards_blacklist）游戏开局时
        由 Logic 抄进 blacklistedCards，模拟器不跑那段，直接写"""
        s = self.o.get("session")
        if s is None or not isinstance(sess, dict):
            return
        s.props["server_time_on_logon"] = {"Ticks": UNIX_EPOCH_TICKS + int(unix_ms) * 10_000}
        s.props["cards_reserve_changes"] = [
            {"activation_date": dict(c.get("activation_date") or {"Ticks": 0}),
             "to_be_reserved": USet(c.get("to_be_reserved") or ()), "coming_back": USet(c.get("coming_back") or ())}
            for c in sess.get("cards_reserve_changes") or []]
        bl = [{"card_type": c.get("card_type", ""), "end_date": dict(c.get("end_date") or {"Ticks": 0})}
              for c in sess.get("cards_blacklist") or []]
        s.props["cards_blacklist"] = bl
        self.o["logic"].props["blacklistedCards"] = {c["card_type"]: c["end_date"] for c in bl}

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
        # 开局时双方费用 / 费用槽为 0（游戏由开局数据设好；没设时原生读出 -100）。只在从开局建局时有效：
        # 研究记录与对局记录的起点都是调度前的第一条局面，之后第一个回合开始把行动方的费用槽加到 1
        if st.get("turn", 99) <= 1:
            for side in (1, 2):
                for f in ("slot", "kredit"):
                    self.vm.call(self.gs, "setKreditSlotBySide" if f == "slot" else "setKreditBySide", side, 0, 0, 0, 0)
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
