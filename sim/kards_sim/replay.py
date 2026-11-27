"""重放：按研究记录（live/simtrace/<match_id>.jsonl）逐条喂动作，与记录的局面比对。处理路径见 docs/SIMULATOR.md 第 1.7 节。

研究记录含隐藏信息（对方手牌、牌库顺序、随机流种子），只在本地离线用。
"""
import json
import os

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


def load_static_order_env():
    """环境变量 KARDS_SIM_STATIC_ORDER：静态卡库顺序文件（live/static_order/<哈希>.json，卡名数组），
    给没带顺序的旧记录用（同一游戏版本的顺序是否不变见 SIMULATOR 3.4）"""
    p = os.environ.get("KARDS_SIM_STATIC_ORDER")
    if not p:
        return None
    with open(p, encoding="utf-8") as fp:
        return json.load(fp)


class ReplayBase:
    """执行动作的部分（与动作从哪来无关）：研究记录的 Replayer 与普通对局记录的 record_replay.RecordReplayer 共用。
    子类建好 self.w（World）、self.vm 后调用 setup_actions()"""

    def setup_actions(self):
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
        if name == "XStartOfGame":                 # 起点已在开局之后（StartOfGameEffects 由起点局面体现）
            return name, None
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
        if name == "XActionHandTargetSelected" and a["aid"] == -1:
            self.player_hand_target(data)
            self.vm.run_latent()
            return name, "PlayerMoves.HandTargetSelected"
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
        if name == "XActionCardToDrawSelected":
            # 界面层提交选择时 resolveSelectCardToDrawPendingQueue 把队首移除（其余是给下一个待选准备界面）；本地执行路径没有这步
            q = self.om.props.get("SelectCardToDrawPendingQueue")
            src = next((d.get("Text") for d in data if d.get("Name") in ("0", "cardTriggeringDraw")), None)
            if q and any(v.get("Name") == "cardBeingPlayed" and str(v.get("Value")) == str(src) for v in q[0].get("Values") or []):
                q.pop(0)
        return name, fn

    def player_hand_target(self, data):
        """我方选手牌目标：照界面层 BP_PlayerMoves_C 的路径执行（ExecuteUbergraph_BP_PlayerMoves @8750 起）。
        它比 OpponentActionsHandTargetSelected 多一步 HandleExtraPlayTriggersAfterSelectHandCard：
        等选完目标才结算的部署（waitWithOnOtherCardPlayedUntilHandTargetSelected）被 B-26 等“部署触发两次”时，
        在这里补上欠着的那次。研究记录里我方动作的子动作就是这条路径生成的"""
        vals = {d["Name"]: d for d in data}
        src = int(vals["0"]["Text"]) if "0" in vals else vals["cardSelectingTarget"]["Value"]
        tgt = int(vals["1"]["Text"]) if "1" in vals else vals["targetCard"]["Value"]
        om, logic, cf, gs = self.om, self.w.o["logic"], self.w.cf, self.w.gs

        def out(r):
            return next(iter(r[1].values()), None)

        # 这次选择消耗掉当前的待选；补触发的部署（HandleExtraPlayTriggersAfterSelectHandCard）会再加一条新的
        om.props["pendingCardsSelectingHandTargets"] = []
        self.vm.call(om, "CreateAction_HandTargetSelected_Start", src, tgt)
        card = out(self.vm.call(logic, "GetCardFromID", src))
        self.vm.call(card, "OnHandTargetSelected", tgt, src)
        self.vm.call(cf, "HandleExtraPlayTriggersAfterSelectHandCard", card)
        if out(self.vm.call(gs, "IsActionProcess")):
            self.vm.call(om, "AddSubActionHandTargetSelected", tgt, src)
        if out(self.vm.call(gs, "GetExecuteWaitPlayFromHand")):
            self.vm.call(cf, "AfterWaitCardPlayFromHand", card, tgt)
        self.vm.call(om, "ExecuteAutoPlayCards")
        self.vm.call(om, "CreateAction_HandTargetSelected_End")


    @staticmethod
    def card_view(c):
        p = c.props
        side = p.get("side")
        return {"side": 0 if side == 1 else 1, "zone": LOC_ZONE.get(p.get("Location")), "slot": p.get("locationNumber"),
                "atk": p.get("maxAttack"), "def": p.get("maxDefense"), "n": p.get("Name")}

    def sim_cards(self):
        """模拟器里的全部卡（CardID > 0）：{id: 卡牌对象}"""
        out = {}
        for o in self.vm.actors_of("BaseCardObject"):
            if o.props.get("CardID", 0) > 0:
                out[o.props["CardID"]] = o
        return out


class Replayer(ReplayBase):
    def __init__(self, prog, trace_path, session=None, server_config=None, static_order=None):
        with open(trace_path, encoding="utf-8") as fp:
            self.ev = [json.loads(ln) for ln in fp]
        self.head = next(e for e in self.ev if e["ev"] == "header")
        self.match_id = self.head["match_id"]
        # 起点：第一条真实动作（XStartOfGame 之后那条）之前的最后一条局面。研究记录的第一条局面可能在调度换牌之前，
        # 而调度不进动作流（MAINTENANCE.md“对局动作流”）
        # 起点：对局最早的一条局面（调度换牌之前）。从它到第一条真实动作之间只有调度（不进动作流），
        # 由 apply_mulligans 按模型补上；不用“第一条动作前的最后一条局面”，因为那可能是调度中途的快照
        self.start = next(i for i, e in enumerate(self.ev) if e["ev"] == "state")
        # 静态卡库顺序（B-084）：参数 > 研究记录的 static_order 事件 > 环境变量 KARDS_SIM_STATIC_ORDER 指的文件
        so = static_order or next((e.get("names") for e in self.ev if e["ev"] == "static_order"), None) or load_static_order_env()
        self.w = World(prog, self.match_id, 1 if self.head["local_side"] == 0 else 2, static_order=so)
        self.vm = self.w.vm
        # 卡池轮换计划：参数给的 > 研究记录 header 里对局当时的 > 导出时的
        sess = session or self.head.get("session") or prog.session
        self.session_src = "arg" if session else "header" if self.head.get("session") else "sim_data" if prog.session else None
        self.w.set_session(sess, self.head.get("unix_ms", 0))
        cfg = server_config or self.head.get("server_config") or prog.server_config
        self.w.set_server_config(cfg)
        first = next(e for e in self.ev if e["ev"] == "state")
        self.cards = self.w.load_state(self.ev[self.start], World.creation_order(first))
        self.setup_actions()
        self.mulligans = self.apply_mulligans(first)

    # ---------------------------------------------------------------- 调度换牌（不进动作流）
    def sync_mulligan(self, st):
        """调度换牌不进动作流（MAINTENANCE.md“对局动作流”），后手的调度可能在第一条动作之后才完成。
        前两个回合里每条动作之前调用：只要记录里某张卡在手牌 / 牌库之间换了位置，就照记录改模拟器（位置、位置号、牌库顺序）。
        返回改了几张。"""
        if st is None or st.get("turn", 99) > 2:
            return 0
        n = 0
        for si, side in ((0, 1), (1, 2)):
            want = {}
            for c in st["zones"][si][0]:
                want[c["id"]] = (3 if side == 1 else 4, c.get("slot", 0))
            for c in st["deck_l" if side == 1 else "deck_r"]:
                want[c["id"]] = (1 if side == 1 else 2, c.get("slot", 0))
            for cid, (loc, slot) in want.items():
                o = self.cards.get(cid)
                if o is None or o.props.get("Location") not in (1, 2, 3, 4):
                    continue
                if o.props.get("Location") != loc or (loc in (3, 4) and o.props.get("locationNumber") != slot):
                    o.props["Location"], o.props["locationNumber"] = loc, slot
                    n += 1
            if n:
                key = "DeckCardIDs_Left" if side == 1 else "DeckCardIDs_Right"
                self.w.gs.props[key] = [c["id"] for c in st["deck_l" if side == 1 else "deck_r"] if c["id"] in self.cards]
        return n

    def apply_mulligans(self, first):
        """调度换牌不进动作流。模型（2026-11-19 五局研究记录实测）：被换掉的牌回牌库，换进来的是调度前牌库顶的同样数量的牌，
        占用被换掉那几张的位置号。换哪几张（玩家的选择）取记录里第一次手牌集合变化的局面；调度后的牌库顺序也取那条局面
        （期间若已抽牌，把抽走的牌放回牌库顶）。返回 {side: (换出, 换进)}"""
        out = {}
        start = self.ev[self.start]
        sts = [e for e in self.ev if e["ev"] == "state"]
        for si, side, dk in ((0, 1, "deck_l"), (1, 2, "deck_r")):
            pre_hand = sorted(first["zones"][si][0], key=lambda c: c.get("slot", 0))
            pre_ids = [c["id"] for c in pre_hand]
            # 跳过调度中途的快照（手牌数一时变少、换出的牌还没回牌库）：取第一条确有牌从手牌回到牌库的局面
            post = swapped = None
            for s in sts:
                if s.get("turn", 99) > 3:
                    break
                ph = {c["id"] for c in s["zones"][si][0]}
                pd = {c["id"] for c in s[dk]}
                sw = [x for x in pre_ids if x not in ph and x in pd]
                if sw:
                    post, swapped = s, sw
                    break
            if post is None:
                continue
            post_hand = {c["id"] for c in post["zones"][si][0]}
            post_deck = [c["id"] for c in post[dk]]
            pre_deck = [c["id"] for c in first[dk]]
            inn = pre_deck[:len(swapped)]
            hand_loc, deck_loc = (3, 1) if side == 1 else (4, 2)
            slots = {c["id"]: c.get("slot", 0) for c in pre_hand}
            for o_id, i_id in zip(swapped, inn):
                o, i = self.cards.get(o_id), self.cards.get(i_id)
                if o is None or i is None:
                    continue
                i.props["Location"], i.props["locationNumber"] = hand_loc, slots[o_id]
                o.props["Location"], o.props["locationNumber"] = deck_loc, 0
            drawn = [x for x in post_hand if x not in pre_ids and x not in inn and x < 1000]
            deck = [x for x in drawn + [x for x in post_deck if x not in drawn] if x in self.cards]
            self.w.gs.props["DeckCardIDs_Left" if side == 1 else "DeckCardIDs_Right"] = deck
            # HandleMulliganResponse：服务器给的新牌库逐张设 locationNumber = 数组下标（之后重洗牌库不再改），
            # 手牌已满时从牌库直接进弃牌堆的牌带着这个位置号
            for k, x in enumerate(deck):
                if self.cards[x].props.get("Location") == deck_loc:
                    self.cards[x].props["locationNumber"] = k
            out[side] = (swapped, inn)
        return out

    def is_mulligan(self, st):
        """记录与模拟器的差异是不是调度换牌：前两个回合里某一方手牌数相同但手牌集合不同"""
        if st is None or st.get("turn", 99) > 2:
            return False
        for si, side in ((0, 1), (1, 2)):
            rec = {c["id"] for c in st["zones"][si][0]}
            sim = {cid for cid, o in self.cards.items() if o.props.get("Location") == (3 if side == 1 else 4)}
            if len(rec) == len(sim) and rec != sim:
                return True
        return False

    def step(self, i):
        """喂第 i 条事件（动作），返回 (全名, 走的函数, 下一条局面, 分歧列表, 调度同步张数)"""
        a = self.ev[i]["a"]
        name, fn = self.apply(a)
        st = None
        for x in self.ev[i + 1:]:
            if x["ev"] == "action":
                break
            if x["ev"] == "state":
                st = x
        return name, fn, st, (self.diff_state(st, self.choice_previews(a)) if st else []) + self.diff_kredits(a) + self.diff_options(a), 0

    def diff_options(self, a):
        """子动作 ZActionSelectCardToDrawPending 的候选（开发 / 选牌，游戏给出的）对模拟器待选队列里同一张来源卡的候选。
        候选多来自静态卡库的随机抽取，局面比对抓不到（选中的牌名由动作给出）：B-084 的候选池顺序即此"""
        want = []
        for name, kvs in a.get("subs") or []:
            if name == "ZActionSelectCardToDrawPending":
                d = {k: (t if t else v) for k, v, t in kvs}
                want.append((d.get("cardBeingPlayed"), d.get("spawnCards") or ""))
        if not want:
            return []
        got = {}
        for item in self.om.props.get("SelectCardToDrawPendingQueue") or []:
            vals = {v.get("Name"): v for v in item.get("Values") or []}
            src = (vals.get("cardBeingPlayed") or {}).get("Value")
            got.setdefault(src, []).append((vals.get("spawnCards") or {}).get("Text") or "")
        out = []
        for src, txt in want:
            try:
                src = int(src)
            except (TypeError, ValueError):
                pass
            if src in got and txt not in got[src]:
                out.append(("options", src, txt, got[src]))
        return out

    def diff_kredits(self, a):
        """我方动作的子动作里每方最后一条 ZActionChangeKredits 的 newKredits 对模拟器的费用（研究记录的局面里没有费用）"""
        last = {}
        for name, kvs in a.get("subs") or []:
            if name == "ZActionChangeKredits":
                d = {k: (t if t else v) for k, v, t in kvs}
                last[d.get("side")] = d.get("newKredits")
        out = []
        for lr, want in last.items():
            side = 1 if lr == "left" else 2 if lr == "right" else None
            if side is None:
                continue
            got = self.vm.call(self.w.gs, "getKreditBySide", side)[1].get("outputKredit")
            if got != want:
                out.append(("kredits", lr, want, got))
        return out

    @staticmethod
    def choice_previews(a):
        """动作停在“从几张里选一张生成”（最后一条子动作是 ZActionSelectCardToDrawPending）时，界面为候选建的预览卡
        会短暂出现在记录的局面里（BP_PlayerMoves CardCreatedForChooseToSpawn，不是规则对象），选完就消失。返回这些候选卡名"""
        subs = a.get("subs") or []
        if not subs or subs[-1][0] != "ZActionSelectCardToDrawPending":
            return set()
        for k, v, t in subs[-1][1]:
            if k == "spawnCards":
                return set(filter(None, t.split(";")))
        return set()

    def state_before(self, i):
        """第 i 条事件（动作）之前的最后一条局面"""
        for j in range(i - 1, -1, -1):
            if self.ev[j]["ev"] == "state":
                return self.ev[j]
            if self.ev[j]["ev"] == "action" and j < i - 1 and False:
                break
        return None

    # ---------------------------------------------------------------- 比对
    def diff_state(self, st, previews=()):
        """VM 里的卡 vs 研究记录的 state：返回不一致的列表。previews：记录里可以多出来的界面预览卡（局内生成、卡名在其中）"""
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
                if not (cid >= 1000 and w["n"] in previews):
                    out.append((cid, w["n"], "missing in sim", w))
                continue
            # 卡名也比（B-084：随机选牌 / 开发选中的牌名不对时，攻防位置可能都对上，原来抓不到）
            for k in ("side", "zone", "slot", "atk", "def", "n"):
                if w[k] != h[k] and not (k in ("slot",) and w["zone"] == 1):
                    out.append((cid, w["n"], k, w[k], h[k]))
        for cid, h in have.items():
            if cid not in want and h["zone"] != 1:
                out.append((cid, "?", "extra in sim", h))
        return out

    def rng_step(self):
        return steps_between(self.match_id, self.w.cf.props["cardsRandomStream"]["Seed"])
