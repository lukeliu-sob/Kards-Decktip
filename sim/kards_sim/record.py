"""普通对局记录（live/matches/<开始时间>.jsonl，MatchRecorder 写出，格式见 docs/DATA_FORMATS.md 第 4 节）→ 模拟器可执行的动作。

对局记录只含玩家看得到的信息：对方手牌、双方牌库顺序、对方开发选中的牌都没有。这里只做“记录动作 → 原始动作”的转换，
确定化（补隐藏信息）见 record_replay.py。原始动作的键位（同研究记录 a.data）按本地执行函数 OpponentActions* 读的键：

- 出牌 XActionPlayCardFromHand：0 卡 id、1 位置号、2 目标卡 id、3 多选一下标、4 卡组代码
- 攻击 XActionAttackCard：0 攻击者、1 目标、2 / 3 两者的卡组代码
- 移动 XActionMoveCardToLine：0 卡 id、1 位置号、2 卡组代码
- 选手牌目标 XActionHandTargetSelected：0 来源卡、1 目标卡
- 选牌 XActionCardToDrawSelected：0 来源卡、1 选项下标、2 选中牌的卡组代码
- 回合开始 / 结束：side（left / right）、reason
"""
import json

from .card_natives import _import_ids

FULL = {"turn_start": "XActionStartOfTurn", "turn_end": "XActionEndOfTurn", "play": "XActionPlayCardFromHand",
        "attack": "XActionAttackCard", "move": "XActionMoveCardToLine", "hand_target": "XActionHandTargetSelected",
        "choose": "XActionCardToDrawSelected", "start": "XStartOfGame", "end_match": "ActionEndMatch"}


def code_of(name):
    """卡名 → 两字母卡组代码（CardLibrary 的表；没有时 None）"""
    return _import_ids()[0].get(name) if name else None


class Record:
    def __init__(self, path):
        with open(path, encoding="utf-8") as fp:
            self.ev = []
            for ln in fp:
                ln = ln.strip()
                if not ln:
                    continue
                try:
                    self.ev.append(json.loads(ln))
                except ValueError:
                    pass                                    # 崩溃时写了一半的行
        self.path = path
        self.head = next(e for e in self.ev if e["type"] == "header")
        self.match_id = self.head.get("match_id")
        # 静态卡库顺序（B-084）：header 的哈希，开局时没读到则是之后的 static_order 事件；内容在 live/static_order/<哈希>.json
        self.static_order_hash = self.head.get("static_order") or next(
            (e.get("hash") for e in self.ev if e["type"] == "static_order"), None)
        self.local_side = self.head.get("local_side")    # "left" / "right"
        # 同一 idx 的 action 可能写了几次（子动作补全后 revised）：取最后一条
        self.actions = {}
        for e in self.ev:
            if e["type"] == "action" and "idx" in e:
                self.actions[e["idx"]] = e

    def side_str(self, who):
        """"me" / "opp" → "left" / "right" """
        mine = self.local_side
        return mine if who == "me" else ("left" if mine == "right" else "right")

    def chosen_card(self, a):
        """我方选牌（choose）选中的牌：子动作 CreateNonVisualCard 的 card_type（CardToDrawSelected.cardID 对应的那张）"""
        subs = a.get("subs") or []
        sel = next((s.get("cardID") for s in subs if s.get("name") == "CardToDrawSelected"), None)
        for s in subs:
            if s.get("name") == "CreateNonVisualCard" and (sel is None or s.get("cardID") == sel):
                return s.get("card_type")
        return None

    def to_raw(self, a, chosen=None, effect=None):
        """记录动作 → {"idx", "aid", "type", "data": [[键, 数值, 文字] …]}；aid = -1 表示我方（本地生成）。
        对方选牌选中的牌记录里没有，由调用方给（chosen = 卡名）；给不出时返回的 data 里那一项是 None。
        对方攻击未摧毁的单位时记录里目标为空（游戏不给），返回 None。effect：对方选牌是不是效果类选择（调用方按记录的
        move 推断：选中的牌生成后直接进弃牌堆）"""
        act = a.get("act")
        full = FULL.get(act)
        if full is None:
            return None
        who = a.get("side")
        # 回合开始 / 结束的归属按回合奇偶 + header.first：记录的 side 来自动作的 player，对方超时 / 掉线的回合里
        # 实测会是我方的 player id（2026-11-18 的记录），原始的 left / right 写记录时又丢了
        first = self.head.get("first")
        if act in ("turn_start", "turn_end") and first in ("me", "opp") and isinstance(a.get("turn"), int) and a["turn"] >= 1:
            who = first if a["turn"] % 2 == 1 else ("opp" if first == "me" else "me")
        me = who == "me"

        def kv(k, text):
            return [k, -1, None if text is None else str(text)]
        if act in ("turn_start", "turn_end"):
            data = [kv("side", self.side_str(who))]
            if act == "turn_end":
                data.append(kv("reason", a.get("reason", "endTurnButton")))
        elif act == "play":
            # 多选一下标：我方取子动作 PlayCardFromHand.chooseOneIndex；对方的记录里没有（缺口，按 0）
            pc = next((s for s in a.get("subs") or [] if s.get("name") == "PlayCardFromHand"), {})
            data = [kv("0", a["id"]), kv("1", a.get("slot", 0)), kv("2", a.get("target_id") or 0),
                    kv("3", pc.get("chooseOneIndex") or a.get("choice") or 0), kv("4", code_of(a.get("card")))]
        elif act == "attack":
            if not a.get("target_id"):
                return None
            data = [kv("0", a["id"]), kv("1", a["target_id"]), kv("2", code_of(a.get("card"))), kv("3", code_of(a.get("target_card")))]
        elif act == "move":
            data = [kv("0", a["id"]), kv("1", a.get("slot", 0)), kv("2", code_of(a.get("card")))]
        elif act == "hand_target":
            data = [kv("0", a["id"]), kv("1", a.get("selected_id"))]
        elif act == "choose":
            name = self.chosen_card(a) if me else chosen
            data = [kv("0", a["id"]), kv("1", a.get("choice") or 0), kv("2", code_of(name))]
            # 键 3 = 效果类选择（BP_PlayerMoves：动作类型以 effect 开头，如天气牌）。记录里没有，推断：选中的牌生成到弃牌堆
            # （我方看子动作 CreateNonVisualCard，对方看 move；对方的连续天气选择缺这一项时选中的牌会留在手牌里）
            subs = a.get("subs") or []
            if (me and any(s.get("name") == "CreateNonVisualCard" and s.get("location") == "Discard" for s in subs)) or (not me and effect):
                data.append(["3", 1, ""])
        elif act == "start":
            data = [["playerID", a.get("player", 0), ""]]
        else:
            data = [kv("reason", a.get("reason")), kv("winner_side", a.get("winner_side"))]
        return {"idx": a["idx"], "aid": -1 if me else a["idx"], "type": full, "data": data}
