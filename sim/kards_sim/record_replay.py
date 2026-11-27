"""用普通对局记录（只有可见信息）重放：确定化补齐隐藏信息，只比对玩家看得到的局面。docs/SIMULATOR.md 第 3 节。

和研究记录（replay.Replayer）比，对局记录缺：双方牌库顺序、对方手牌是哪些牌、对方开发选中的牌、对方调度。这里：

- 卡名：记录里所有出现过的 (id, 卡名)（出牌、揭示、目标、子动作 …）；没露面的 id 按卡组清单剩下的卡名补
  （我方 = 开局手牌 + header.me.deck，对方 = 结束时的 opp_deck）。开局卡的 id 每方 40 个，从总部 id 起连续。
- 牌库顺序：我方按记录里从牌库抽到的先后排；每条动作之前再把这条动作里我方会从牌库抽到的牌挪到牌库顶（记录的 move），
  对方手牌已满抽到直接进弃牌堆的牌（露出 id 的普通抽牌）也一样。
  对方按卡在记录里第一次露面的先后排，开局手牌取最前面的几张；对方出牌时那张不在模拟器的对方手牌里，就和一张
  之后不会露面（或最晚露面）的手牌对调（repairs 记下次数）。
- 我方调度照记录的 mulligan；对方调度不知道，当作没换。
- 对方开发选中的牌：之后露面时的卡名（opp_generated 给出生成牌 id），没露面就取模拟器候选里的第一张。
- 对方攻击未摧毁的单位时记录里没有目标：跳过这条动作（gaps 记下）。
- 建卡顺序（= AllCardsInBattle 的遍历顺序，随机选牌的候选顺序）跟着调度前的牌库顺序走，也是隐藏的。随机取数的步数与候选顺序无关，
  所以随机流不受影响，只是选中的牌可能不同：search_order 在第一处“同一方同一牌区，记录有 X、模拟器有 Y”的分歧上对调 X、Y 的
  建卡顺序重放，分歧后移就保留。
- 对方没露面的牌早被普通抽牌抽走的，模拟器不知道，按卡名找牌（“抽 1 张 IJN 御藏号”）时会多抽：每条动作之后比对方牌库张数
  （opp_hidden），模拟器少了就记下多抽到的牌，search_order 下一轮把它放进对方开局手牌。
- 打出的单位攻防与记录（move 的 atk / def）不同：手牌里的随机加成给了别的牌，同样按建卡顺序对调（候选是身上有加成的同方牌）。

- 对方打出“手牌最左 / 最右时效果不同”的牌：对方手牌顺序隐藏，按这条动作公开的伤害 / 摧毁试出位置（_infer_hand_position）。
- 每条动作之后：我方从牌库拿走的牌、我方子动作的压制目标、伤害与摧毁和模拟器不同时，把 (记录的, 模拟器的) 交给建卡顺序推断
  （按条件随机找牌 / 随机选目标的候选顺序跟着建卡顺序）。对方打出的单位攻防不对时还试对调初始牌库位置（deck_swaps）。

- 离开我方手牌的牌（对方“军情五处”随机洗回）、我方生成的牌（“巨人计算机”复制对方牌库：对调对方初始牌库位置）
  与记录不同时同样交给推断。我方洗牌：按子动作 NewDeck 把牌库摆成记录的顺序，洗牌前顺序已知时顺带检验随机流（_DeckHook，
  shuffle_checks）；我方开发选项只做诊断（option_diffs）。docs/SIMULATOR.md 3.3 节。

比对（diff_visible）：每条 state 事件（回合开始的可见局面）对模拟器：双方总部 / 前线的 id、卡名、位置号、攻防，
我方手牌，各区张数。
"""
import copy
import json
import os
from collections import Counter

from .record import Record, code_of
from .replay import ReplayBase, LOC_ZONE, load_static_order_env
from .vm import UObj
from .world import World, prog_memo

ZONES = ("hand", "deck", "hq", "discard", "frontline")
_DEBUG = bool(os.environ.get("RECORD_REPLAY_DEBUG"))


class _DeckHook:
    """我方子动作 NewDeck（洗牌后的完整牌库顺序，可见）：模拟器洗我方牌库时（ShuffleDeckBySide 里的 SetDeckBySide）
    换成记录的顺序，之后随机选牌库里的牌（对方“巨人计算机”复制我方牌库）、牌库顶效果的候选就是真的；
    洗之前的牌库已经是记录给的顺序时，模拟器自己洗出的顺序应与记录相同——不同说明随机流此前已错开（shuffle_checks）。
    用对象而不是闭包：深拷贝试算时跟着拷到新的重放对象上"""

    def __init__(self, rr, f, kind):
        self.rr, self.f, self.kind = rr, f, kind

    def __call__(self, vm, obj, vals):
        rr = self.rr
        if self.kind == "shuffle":
            if vals.get("sideToShuffle") == rr.side_enum["me"]:
                # 洗牌前的真实顺序：这条动作里前面生成进牌库时的 NewDeck（不经洗牌，牌库内容与现在相同的最后一条）
                key = rr._deck_key("me")
                cur = list(rr.w.gs.props.get(key) or [])
                pre = [ids for sh, ids in rr._newdecks if not sh and sorted(ids) == sorted(cur)]
                if pre:
                    rr.w.gs.props[key] = list(pre[-1])
                    rr._my_deck_known = True
            rr._in_shuffle += 1
            try:
                return self._orig(vm, obj, vals)
            finally:
                rr._in_shuffle -= 1
        if rr._in_shuffle and vals.get("deckSide") == rr.side_enum["me"] and any(sh for sh, _ in rr._newdecks):
            got = list(vals.get("deckCardIDs") or [])
            # 生成进牌库（SpawnCardInDeckBySide → AddCardToDeckBySide，不经洗牌）也发 NewDeck：按牌库内容找对应的那条
            k = next((k for k, (sh, rec) in enumerate(rr._newdecks) if sh and sorted(rec) == sorted(got)), None)
            if k is not None:
                rec = rr._newdecks[k][1]
                del rr._newdecks[:k + 1]
                rr.shuffle_checks.append((getattr(rr, "_cur_idx", None), rr._my_deck_known, got == rec))
                rr._my_deck_known = True
                vals = dict(vals, deckCardIDs=list(rec))
        return self._orig(vm, obj, vals)

    def _orig(self, vm, obj, vals):
        del vm.fast[self.f]
        try:
            return vm.run_bp(self.f, obj, vals)
        finally:
            vm.fast[self.f] = self


class RecordReplayer(ReplayBase):
    def __init__(self, prog, path, session=None, server_config=None, order_swaps=(), opp_in_hand=(), deck_swaps=()):
        """order_swaps：建卡顺序里要对调的 (id, id)；opp_in_hand：放进对方开局手牌的 id；deck_swaps：对方初始牌库里
        对调位置的 (id, id)（都由 search_order 推断）"""
        self.order_swaps = list(order_swaps)
        self.deck_swaps = list(deck_swaps)
        self.opp_in_hand = list(opp_in_hand)
        self.extra_draws = []
        self.error = None
        self._last_options = {}
        self.R = R = Record(path) if isinstance(path, str) else path
        self.my_si = 0 if R.local_side == "left" else 1
        self.side_enum = {"me": 1 if R.local_side == "left" else 2}
        self.side_enum["opp"] = 3 - self.side_enum["me"]
        self.w = World(prog, R.match_id, self.side_enum["me"], static_order=self._static_order())
        self.vm = self.w.vm
        # 卡池轮换计划与服务器配置：参数 > 记录 header（B-082 起自带对局当时的）> 导出
        self.w.set_session(session or R.head.get("session") or prog.session, R.head.get("start_unix_ms", 0))
        self.w.set_server_config(server_config or R.head.get("server_config") or prog.server_config)
        self.repairs, self.gaps = [], []
        self.names = self._collect_names()
        first = self._first_state()
        order = World.creation_order(first)
        for a, b in self.order_swaps:
            if a in order and b in order:
                i, j = order.index(a), order.index(b)
                order[i], order[j] = order[j], order[i]
        self.order = order
        self.cards = self.w.load_state(first, order)
        self.setup_actions()
        self._apply_my_mulligan()
        self._newdecks, self._in_shuffle, self.shuffle_checks, self._my_deck_known = [], 0, [], False
        self.option_diffs = []
        for cls, fn, kind in (("BP_CardFunctions_C", "ShuffleDeckBySide", "shuffle"), ("BP_GameState_Battle_C", "SetDeckBySide", "set")):
            f = prog.classes[cls].funcs.get(fn)
            if f is not None:
                self.vm.fast[f] = _DeckHook(self, f, kind)

    def _static_order(self):
        """静态卡库顺序（B-084）：记录带的哈希 → 记录目录旁的 static_order/<哈希>.json；没有时看环境变量 KARDS_SIM_STATIC_ORDER"""
        h, R = self.R.static_order_hash, self.R
        if h and isinstance(getattr(R, "path", None), str):
            p = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(R.path))), "static_order", h + ".json")
            if os.path.exists(p):
                with open(p, encoding="utf-8") as fp:
                    return json.load(fp)
        return load_static_order_env()

    # ---------------------------------------------------------------- 确定化
    def _collect_names(self):
        names = {}

        def walk(x):
            if isinstance(x, dict):
                for ik, nk in (("id", "card"), ("target_id", "target_card"), ("selected_id", "selected_card"),
                               ("cardID", "cardType"), ("cardID", "card_type")):
                    if isinstance(x.get(ik), int) and isinstance(x.get(nk), str) and x[nk]:
                        names.setdefault(x[ik], x[nk])
                for v in x.values():
                    walk(v)
            elif isinstance(x, list):
                for v in x:
                    walk(v)
        for e in self.R.ev:
            walk(e)
        return names

    def _first_appearance(self, ids):
        """ids 里每个 id 在记录里第一次出现（任何字段）的事件序号"""
        first = {}
        for k, e in enumerate(self.R.ev):
            stack = [e]
            while stack:
                x = stack.pop()
                if isinstance(x, dict):
                    for ik in ("id", "target_id", "selected_id", "cardID"):
                        v = x.get(ik)
                        if isinstance(v, int) and v in ids and v not in first:
                            first[v] = k
                    stack.extend(x.values())
                elif isinstance(x, list):
                    stack.extend(x)
        return first

    def _first_state(self):
        """调度前的开局局面（研究记录 state 的格式）：已知的照记录，隐藏的确定化"""
        R = self.R
        st0 = next(e for e in R.ev if e["type"] == "state")
        mul = next((e for e in R.ev if e["type"] == "mulligan"), None)
        my_hand = [c["id"] for c in (mul["opening"] if mul and mul.get("known") else st0["me"]["hand"])]
        my_hq = st0["me"]["hq"][0]["id"]
        opp_hq = st0["opp"]["hq"][0]["id"]
        self.hq_name = {my_hq: st0["me"]["hq"][0]["card"], opp_hq: st0["opp"]["hq"][0]["card"]}
        self.hq_ids = {"me": my_hq, "opp": opp_hq}
        my_ids = [i for i in range(my_hq + 1, my_hq + 40)]
        opp_ids = [i for i in range(opp_hq + 1, opp_hq + 40)]
        # 卡名：已知的 + 卡组清单里剩下的
        my_pool = Counter(self.names.get(i) for i in my_hand)
        for c in R.head.get("me", {}).get("deck") or []:
            my_pool[c["card"]] += c["count"]
        od = next((e for e in R.ev if e["type"] == "opp_deck"), None)
        opp_pool = Counter({c["card"]: c["count"] for c in (od["cards"] if od else [])})
        for ids, pool in ((my_ids, my_pool), (opp_ids, opp_pool)):
            for i in ids:
                n = self.names.get(i)
                if n and pool.get(n, 0) > 0:
                    pool[n] -= 1
            rest = sorted(pool.elements())
            for i in ids:
                if i not in self.names and rest:
                    self.names[i] = rest.pop(0)
        # 我方牌库：从牌库抽到的先后（调度换进来的在最前）
        drawn = []
        if mul and mul.get("known"):
            drawn += [c["id"] for c in mul.get("drawn") or []]
        for e in R.ev:
            if e["type"] == "move" and e.get("side") == "me" and e.get("from") == "deck" and e.get("id") in my_ids:
                if e["id"] not in drawn:
                    drawn.append(e["id"])
        my_deck = [i for i in drawn if i not in my_hand] + [i for i in my_ids if i not in drawn and i not in my_hand]
        # 对方：按第一次露面排；开局手牌取最前面的几张
        fa = self._first_appearance(set(opp_ids))
        order = sorted((i for i in opp_ids if i in fa), key=lambda i: fa[i]) + [i for i in opp_ids if i not in fa]
        # 对方普通抽牌记录里不带 id：带 id 抽到手里（move 的 action = draw）的是卡牌自己揭示的特殊抽取（如“在第四回合抽取”），
        # 这些牌不能被普通抽牌提前抽走，放到牌库底。手牌已满抽到直接进弃牌堆的（discard_from_deck）是普通抽牌，由 run 挪到牌库顶
        special = []
        for k, e in enumerate(R.ev):
            if e["type"] == "move" and e.get("side") == "opp" and e.get("action") == "draw" and fa.get(e.get("id")) == k \
                    and e["id"] not in special:
                special.append(e["id"])
        order = [i for i in order if i not in special] + special
        # 对方牌库顺序的推断（“牌库顶的单位 +1+1”之类：打出时攻防与记录不同，加成给了模拟器牌库里的另一张）
        for x, y in self.deck_swaps:
            if x in order and y in order:
                i, j = order.index(x), order.index(y)
                order[i], order[j] = order[j], order[i]
        n_hand = st0["opp"].get("hand_count", 4)
        opp_hand, opp_deck = order[:n_hand], order[n_hand:]
        # 推断出“早就被普通抽牌抽走、一直没露面”的牌：放进开局手牌，换出一张同样没露面的
        for x in self.opp_in_hand:
            if x in opp_deck:
                out = next((h for h in reversed(opp_hand) if h not in fa and h not in self.opp_in_hand), None)
                if out is None:                        # 开局手牌都会露面：放到牌库顶，第一次普通抽牌就抽走
                    opp_deck.remove(x)
                    opp_deck.insert(0, x)
                    continue
                opp_hand[opp_hand.index(out)] = x
                opp_deck[opp_deck.index(x)] = out

        def card(i, slot):
            return {"id": i, "n": self.names.get(i) or self.hq_name.get(i), "slot": slot, "atk": 0, "def": 0}
        zones = [[[] for _ in range(8)] for _ in range(2)]
        osi = 1 - self.my_si
        zones[self.my_si][0] = [card(i, k) for k, i in enumerate(my_hand)]
        zones[osi][0] = [card(i, k) for k, i in enumerate(opp_hand)]
        zones[self.my_si][2] = [card(my_hq, 0)]
        zones[osi][2] = [card(opp_hq, 0)]
        decks = {self.my_si: [card(i, k) for k, i in enumerate(my_deck)], osi: [card(i, k) for k, i in enumerate(opp_deck)]}
        return {"turn": 1, "zones": zones, "deck_l": decks[0], "deck_r": decks[1]}

    def _deck_key(self, who):
        return "DeckCardIDs_Left" if self.side_enum[who] == 1 else "DeckCardIDs_Right"

    def _apply_my_mulligan(self):
        """我方调度（记录的 mulligan）：换进来的占换出那几张的位置号，换出的回牌库底；牌库按数组下标重编位置号
        （同研究记录的调度模型，replay.Replayer.apply_mulligans）"""
        mul = next((e for e in self.R.ev if e["type"] == "mulligan"), None)
        if not mul or not mul.get("known"):
            return
        hand_loc, deck_loc = (3, 1) if self.side_enum["me"] == 1 else (4, 2)
        key = self._deck_key("me")
        deck = list(self.w.gs.props[key])
        for o_c, i_c in zip(mul.get("returned") or [], mul.get("drawn") or []):
            o, i = self.cards.get(o_c["id"]), self.cards.get(i_c["id"])
            if o is None or i is None:
                continue
            i.props["Location"], i.props["locationNumber"] = hand_loc, o.props.get("locationNumber", 0)
            o.props["Location"] = deck_loc
            deck = [x for x in deck if x != i_c["id"]] + [o_c["id"]]
        self.w.gs.props[key] = deck
        for k, x in enumerate(deck):
            if x in self.cards and self.cards[x].props.get("Location") == deck_loc:
                self.cards[x].props["locationNumber"] = k

    def _arrange_draws(self, ids, who="me"):
        """这条动作里这一方会从牌库抽到的牌（按先后）挪到牌库顶（DeckCardIDs 下标 0 是顶）"""
        key = self._deck_key(who)
        deck = list(self.w.gs.props[key])
        want = [i for i in ids if i in deck]
        if want and deck[:len(want)] != want:
            self.w.gs.props[key] = want + [x for x in deck if x not in want]
            if who == "me":
                self._my_deck_known = False          # 确定化挪动了牌库顺序：之后的洗牌不能当随机流校验

    def _place_opp(self, ids, at):
        """把对方牌库里的 ids 挪到牌库第 at 张起（at = 这条动作里排在前面的普通抽牌张数）"""
        key = self._deck_key("opp")
        deck = list(self.w.gs.props[key])
        want = [i for i in ids if i in deck]
        if not want:
            return
        rest = [x for x in deck if x not in want]
        self.w.gs.props[key] = rest[:at] + want + rest[at:]

    def _ensure_opp_in_hand(self, cid, pos):
        """对方出牌 cid 时它应在模拟器的对方手牌里；不在（还在牌库）就和一张手牌对调"""
        hand_loc, deck_loc = (3, 1) if self.side_enum["opp"] == 1 else (4, 2)
        sim = self.sim_cards()
        x = sim.get(cid)
        if x is None or x.props.get("Location") == hand_loc:
            return
        if x.props.get("Location") != deck_loc:
            return                                            # 在场上 / 弃牌堆：真分歧，让比对报出来
        fa = self._first_appearance({o.props["CardID"] for o in sim.values() if o.props.get("Location") == hand_loc
                                     and o.props.get("side") == self.side_enum["opp"]})
        hand = [o for o in sim.values() if o.props.get("Location") == hand_loc and o.props.get("side") == self.side_enum["opp"]
                and o.props["CardID"] not in self.opp_in_hand]
        if not hand:
            return
        # 之后不再露面的优先，其次最晚露面的；已经露过面（在 pos 之前）的不动
        hand.sort(key=lambda o: -(fa.get(o.props["CardID"], 10 ** 9)))
        y = hand[0]
        if fa.get(y.props["CardID"], 10 ** 9) <= pos:
            return
        key = self._deck_key("opp")
        deck = list(self.w.gs.props[key])
        yid = y.props["CardID"]
        deck = [yid if d == cid else d for d in deck]
        self.w.gs.props[key] = deck
        x.props["Location"], y.props["Location"] = y.props["Location"], x.props["Location"]
        x.props["locationNumber"], y.props["locationNumber"] = y.props.get("locationNumber", 0), deck.index(yid)
        self.repairs.append((cid, yid))

    def _opp_created(self, pos, a):
        """对方这条动作公开生成的牌（move created，天气牌选中后直接进弃牌堆等）：同一时刻的 move，可能排在同一时刻的
        下一条动作（如回合结束）之后。返回 move 事件或 None"""
        t = a.get("t", 0)
        for e in self.R.ev[pos + 1:pos + 16]:
            if e.get("t", t) - t > 0.3:
                break
            if e["type"] == "action" and e.get("act") not in ("turn_end", "turn_start"):
                break
            if e["type"] == "move" and e.get("side") == "opp" and e.get("action") == "created" and e.get("card"):
                return e
        return None

    def _next_opp_choose_id(self, pos):
        """这条动作之后、本回合内对方的下一条动作若是选牌（choose），返回其来源卡 id"""
        for e in self.R.ev[pos + 1:pos + 40]:
            if e["type"] != "action":
                continue
            if e.get("act") == "turn_end" or e.get("side") != "opp":
                return None
            return e.get("id") if e.get("act") == "choose" else None
        return None

    def _choose_one_index(self, pos, a):
        """对方打出抉择牌（chooseOneCards，如“德意志帝国研发”）：记录里没有选了第几项。选中项生成的牌多半公开
        （move created / reveal），就在局面的深拷贝上逐项试，取生成的牌与记录一致的那项；推断不了返回 None（按 0）"""
        c = self.vm.prog.classes.get((a.get("card") or "") + "_C")
        n = len((c.defaults.get("chooseOneCards") or []) if c else [])
        if n < 2:
            return None
        t = a.get("t", 0)
        want = set()
        for e in self.R.ev[pos + 1:pos + 16]:
            if e.get("t", t) - t > 0.3 or (e["type"] == "action" and e.get("act") not in ("turn_end", "turn_start")):
                break
            if e["type"] == "move" and e.get("side") == "opp" and e.get("action") == "created" and e.get("card"):
                want.add(e["card"])
        before = set(self.sim_cards())
        # 选中项生成的牌进了对方手牌（不公开移动）时，卡名在之后的动作 / 事件里才露出（“第 44 特混舰队”选“大风”，
        # 下一条是对 11001 号“大风”的选择）：同一回合里出现的、这条动作之前不存在的局内生成 id → 卡名，按 id 比
        want_id = {}
        for e in self.R.ev[pos + 1:pos + 80]:
            if e["type"] == "action" and e.get("act") == "turn_end":
                break
            cid, nm = e.get("id"), e.get("card")
            if isinstance(cid, int) and cid >= 1000 and cid not in before and nm and e.get("side") in (None, "opp"):
                want_id.setdefault(cid, nm)
        if not want and not want_id:
            return None
        memo = prog_memo(self.vm.prog, self.R)
        for k in range(n):
            trial = copy.deepcopy(self, dict(memo))       # memo 每次复制：deepcopy 会往里记已拷贝的对象
            try:
                trial.apply(self.R.to_raw(dict(a, choice=k)))
            except Exception:                    # noqa: BLE001
                continue
            cards = trial.sim_cards()
            got = {o.props.get("Name") for cid, o in cards.items() if cid not in before}
            # 按 id 比：这一项生成了这个 id 且卡名对上（没生成的 id 不算证据：可能是之后别的牌生成的）
            hit = [cid for cid, nm in want_id.items() if cid in cards and cid not in before and cards[cid].props.get("Name") == nm]
            miss = [cid for cid, nm in want_id.items() if cid in cards and cid not in before and cards[cid].props.get("Name") != nm]
            if want <= got and not miss and (hit or not want_id or want):
                return k
        return None

    _POS_FUNCS = ("WasLeftMostCardWhenPlayedFromHand", "WasRightMostCardWhenPlayedFromHand")
    _pos_users = {}

    def _uses_hand_position(self, name):
        """卡牌类的字节码里判断“打出时是不是手牌最左 / 最右”（BP_CardFunctions_C.WasLeftMost… / WasRightMost…）"""
        hit = RecordReplayer._pos_users.get(name)
        if hit is None:
            c = self.vm.prog.classes.get((name or "") + "_C")
            hit = False
            for f in (c.funcs.values() if c else ()):
                if any(k in repr(f.code[0]) for k in self._POS_FUNCS):
                    hit = True
                    break
            RecordReplayer._pos_users[name] = hit
        return hit

    def _outcome_want(self, pos, done):
        """这条动作公开的结果：各卡防御变化（hp 事件）与被摧毁的卡（move destroyed）"""
        want, dead = {}, set()
        for f in self.R.ev[pos + 1:]:
            if f["type"] == "action" and f.get("idx") not in done:
                break
            if f["type"] == "hp" and isinstance(f.get("id"), int) and f.get("change") is not None:
                want[f["id"]] = want.get(f["id"], 0) + f["change"]
            elif f["type"] == "move" and f.get("action") == "destroyed" and isinstance(f.get("id"), int):
                dead.add(f["id"])
        return want, dead

    def _defense(self, o):
        _, outs = self.vm.call(o, "getTotalDefense")
        return list(outs.values())[-1] if outs else 0

    def _infer_hand_position(self, pos, done, a):
        """对方打出“手牌最左 / 最右时效果不同”的牌（如第 44 特混舰队：最左时 3 点伤害，否则 2 点）：对方手牌的排列是隐藏的。
        在深拷贝上把这张牌分别放到最左 / 最右 / 中间（与那张牌对调手牌位置号）执行这条动作，取防御变化与摧毁结果
        和记录一致的排法，对调保留到之后（对方手牌顺序是同一份隐藏信息）"""
        if not self._uses_hand_position(a.get("card")):
            return
        want, dead = self._outcome_want(pos, done)
        if not want and not dead:
            return
        hand_loc = 3 if self.side_enum["opp"] == 1 else 4
        sim = self.sim_cards()
        me = sim.get(a.get("id"))
        hand = sorted((o for o in sim.values() if o.props.get("Location") == hand_loc and o.props.get("side") == self.side_enum["opp"]),
                      key=lambda o: o.props.get("locationNumber", 0))
        if me is None or me not in hand or len(hand) < 2:
            return
        others = [o for o in hand if o is not me]
        cands = [None, hand[0], hand[-1]] + ([others[len(others) // 2]] if len(others) >= 2 else [])
        memo = prog_memo(self.vm.prog, self.R)
        raw = self.R.to_raw(a)
        if raw is None:
            return
        best, best_score = None, None
        tried = set()
        for c in cands:
            if c is me or (c is not None and id(c) in tried):
                continue
            if c is not None:
                tried.add(id(c))
            trial = copy.deepcopy(self, dict(memo))       # memo 每次复制：deepcopy 会往里记已拷贝的对象
            ts = trial.sim_cards()
            if c is not None:
                x, y = ts[me.props["CardID"]], ts[c.props["CardID"]]
                x.props["locationNumber"], y.props["locationNumber"] = y.props.get("locationNumber", 0), x.props.get("locationNumber", 0)
            before = {i: trial._defense(ts[i]) for i in want if i in ts}
            try:
                trial.vm.step_limit = trial.vm.steps + 2_000_000
                trial.apply(raw)
            except Exception as ex:              # noqa: BLE001
                if _DEBUG:
                    print("hand_pos trial", c and c.props["CardID"], "error", ex)
                continue
            ts = trial.sim_cards()
            if _DEBUG:
                print("hand_pos trial", c and c.props["CardID"], {i: (before.get(i), trial._defense(ts[i])) for i in want if i in ts})
            score = sum(1 for i, d in want.items() if i in before and trial._defense(ts[i]) - before[i] == d) + \
                sum(1 for i in dead if i in ts and ts[i].props.get("Location") == 8)
            if best_score is None or score > best_score:
                best, best_score = c, score
        if best is not None:
            x, y = me, best
            x.props["locationNumber"], y.props["locationNumber"] = y.props.get("locationNumber", 0), x.props.get("locationNumber", 0)
            self.repairs.append(("hand_pos", me.props["CardID"], best.props["CardID"]))

    def _opp_choice(self, pos, a):
        """对方开发选中的牌：这条动作里公开生成的牌（move created，如天气牌选中后直接进弃牌堆）；opp_generated 给的生成牌 id
        之后露面时的卡名；否则模拟器候选的第一张"""
        mv = self._opp_created(pos, a)
        if mv is not None:
            return mv["card"]
        for e in self.R.ev[pos:pos + 8]:
            if e["type"] == "opp_generated" and abs(e.get("t", 0) - a.get("t", 0)) < 0.5:
                n = e.get("card") or self.names.get(e.get("id"))
                if n:
                    return n
                break
        # 选中的牌进了对方手牌（不公开移动）：之后同一回合露出的、现在还不存在的局内生成 id 的卡名若在候选里，就是它
        # （“第 44 特混舰队”选“大风”，下一条动作是对 11001 号“大风”的选择；选错了天气牌，后面随机挑变体的步数就不同）
        opts_all = {x for opts in self._pending_options() for x in opts if x and x != "None"}
        if opts_all:
            existing = set(self.sim_cards())
            for e in self.R.ev[pos + 1:pos + 80]:
                if e["type"] == "action" and e.get("act") == "turn_end":
                    break
                cid, nm = e.get("id"), e.get("card")
                if isinstance(cid, int) and cid >= 1000 and cid not in existing and nm in opts_all:
                    return nm
        for opts in self._pending_options():
            n = next((x for x in opts if x and x != "None"), None)
            if n:
                return n
        # 队列里没有：对方的连续开发（如英国太平洋舰队的第二次）本地客户端不建待选（IsSideActive 只对本地方为真），
        # 结果由服务器动作给出。选中的牌我方看不到，用这张来源卡上一次的候选补一个合法的牌名
        n = self._last_options.get(a.get("id"))
        return n if n else self._spawn_option(a.get("id"))

    def _pending_options(self):
        """模拟器里待选队列各项的候选卡名（SelectCardToDrawPendingQueue 的 spawnCards，分号分隔，可能有空位）"""
        out = []
        for item in self.om.props.get("SelectCardToDrawPendingQueue") or []:
            for v in item.get("Values") or []:
                if v.get("Name") == "spawnCards" and v.get("Text"):
                    out.append(v["Text"].split(";"))
        return out

    def _spawn_option(self, cid):
        """来源卡没有候选记录（如对方汉普郡团的部署选牌：对方的待选本地不建）：在深拷贝上调用它的 GetChooseSpawnCards，
        取第一张有效的候选（选中的牌我方看不到，只要是合法牌名就不影响可见局面；深拷贝里调用，不动随机流）"""
        o = self.sim_cards().get(cid)
        if o is None or self.vm.find_func(o.cls, "GetChooseSpawnCards") is None:
            return None
        trial = copy.deepcopy(self, prog_memo(self.vm.prog, self.R))
        try:
            _, outs = trial.vm.call(trial.sim_cards()[cid], "GetChooseSpawnCards")
        except Exception:                        # noqa: BLE001
            return None
        for c in outs.get("Cards") or []:
            if isinstance(c, UObj) and c.props.get("Name") not in (None, "", "None"):
                return c.props["Name"]
        return None

    # ---------------------------------------------------------------- 重放
    def run(self, on_state=None):
        """按记录的事件顺序执行动作；每条 state 事件比对一次。返回 [(动作 idx, state 的回合, 分歧列表)]"""
        R = self.R
        done, out = set(), []
        started = False
        for pos, e in enumerate(R.ev):
            if e["type"] == "action" and e.get("idx") not in done:
                idx = e["idx"]
                done.add(idx)
                a = R.actions[idx]
                if a.get("act") in ("start", "end_match"):
                    continue
                if a.get("act") in ("play", "attack", "move") and not a.get("card") and self.names.get(a.get("id")):
                    a = dict(a, card=self.names[a["id"]])    # 动作里缺卡名（对方回合开始生成的牌）：取别的事件里的卡名
                started = True
                draws, opp_full, opp_named, opp_delta, hand_out = [], [], [], 0, []
                opp_effect = False
                for f in R.ev[pos + 1:]:
                    if f["type"] == "action" and f.get("idx") not in done:
                        break
                    if f["type"] == "move" and f.get("from") == "hand" and f.get("side") == "me" and f.get("id") is not None:
                        hand_out.append(f["id"])
                    if f["type"] == "move" and f.get("from") == "deck":
                        if f.get("side") == "me":
                            draws.append(f["id"])
                        elif f.get("action") == "discard_from_deck":
                            opp_full.append(f["id"])
                        elif f.get("action") == "draw":
                            opp_named.append(f["id"])
                    elif f["type"] == "opp_hidden":
                        opp_delta += f.get("deck_delta") or 0
                # 我方动作带子动作（DrawCardFromDeck）时按子动作的抽牌先后：move 事件的先后不一定对（抽到即打出的牌，
                # 如“抵抗”抽到就打出再抽一张，记录里先写了后抽的那张 draw，再写它自己的 discard_from_deck）
                sub_draws = [s.get("cardID") for s in e.get("subs") or []
                             if s.get("name") == "DrawCardFromDeck" and s.get("side") == R.local_side and not s.get("spawnInHand")]
                if sub_draws:            # move 事件可能排在下一条动作之后（同一时刻），子动作里的抽牌也算
                    draws = sub_draws + [i for i in draws if i not in sub_draws]
                self._arrange_draws(draws, "me")
                # 对方：手牌满进弃牌堆的是普通抽牌，放牌库顶；露出 id 抽到手里的（按卡名找牌 / 自己抽自己）放在
                # 这条动作的普通抽牌之后：普通抽牌张数 = 牌库减少的张数 - 露出 id 的张数
                normal = max(len(opp_full), -opp_delta - len(opp_named))
                self._arrange_draws(opp_full, "opp")
                if opp_named:
                    self._place_opp(opp_named, normal)
                if a.get("side") == "opp" and a.get("act") == "play":
                    self._ensure_opp_in_hand(a["id"], pos)
                for item in self.om.props.get("SelectCardToDrawPendingQueue") or []:
                    vals = {v.get("Name"): v for v in item.get("Values") or []}
                    if "spawnCards" in vals and vals["spawnCards"].get("Text"):
                        n = next((x for x in vals["spawnCards"]["Text"].split(";") if x and x != "None"), None)
                        if n:
                            self._last_options[vals.get("cardBeingPlayed", {}).get("Value")] = n
                chosen = self._opp_choice(pos, a) if a.get("side") == "opp" and a.get("act") == "choose" else None
                if chosen and a.get("choice") is None:
                    # 选项下标与选中的牌对应（候选里可能有空位，如汉普郡团的第一项）
                    k = next((opts.index(chosen) for opts in self._pending_options() if chosen in opts), None)
                    if k is not None:
                        a = dict(a, choice=k)
                if a.get("side") == "opp" and a.get("act") == "choose":
                    mv = self._opp_created(pos, a)
                    opp_effect = mv is not None and mv.get("to") == "discard"
                    # 生成的牌进弃牌堆也可能是被立刻打出（天气牌“狂风”作为天气位打出，之后再对它选一次变体）：
                    # 下一条对方动作若是对这张牌的选择，它是来源卡、不是效果类选择（2026-11-27 090934 #48）
                    if opp_effect and self._next_opp_choose_id(pos) == mv.get("id"):
                        opp_effect = False
                if a.get("side") == "opp" and a.get("act") == "play":
                    k = self._choose_one_index(pos, a)
                    if k is not None:
                        a = dict(a, choice=k)
                    self._infer_hand_position(pos, done, a)
                raw = R.to_raw(a, chosen, opp_effect)
                if raw is None or any(x[2] is None and x[0] != "playerID" for x in raw["data"]):
                    self.gaps.append((idx, a.get("act"), a.get("side")))
                    continue
                self.vm.step_limit = self.vm.steps + 2_000_000
                self._cur_idx = idx
                # 我方子动作 NewDeck：(是否洗牌, 牌库顺序)；生成进牌库的那种（deckSpawn）给的是洗牌前的顺序
                self._newdecks = [(bool(s.get("shuffle")), [int(x) for x in str(s.get("cards") or "").split(";") if x.strip().lstrip("-").isdigit()])
                                  for s in e.get("subs") or [] if s.get("name") == "NewDeck" and s.get("side") == R.local_side]
                before = self._opp_hand_ids()
                before_loc = {cid: o.props.get("Location") for cid, o in self.sim_cards().items()}
                before_def = {cid: self._defense(o) for cid, o in self.sim_cards().items() if o.props.get("Location") in (5, 6, 7)}
                before_pin = self._pinned()
                try:
                    self.apply(raw)
                except Exception as ex:                 # noqa: BLE001  执行出错（多半是动作引用的牌模拟器里没有）：报出来，停在这里
                    sim = self.sim_cards()
                    refs = [int(x[2]) for x in raw["data"] if x[0] in ("0", "1", "2") and str(x[2]).isdigit() and int(x[2]) > 0]
                    self.error = (idx, a.get("act"), a.get("side"), "%s: %s" % (type(ex).__name__, ex),
                                  " <- ".join(getattr(ex, "kloc", [])[:4]),
                                  {r: (sim[r].props.get("Name"), sim[r].props.get("Location")) if r in sim else None for r in refs})
                    break
                self.last_idx = idx
                if opp_full:
                    self._fix_opp_burn(opp_full, before_loc)
                self._check_opp_deck(pos, done, before, idx)
                # 离开手牌的 move 可能晚一条动作才记下（对方出牌的效果排在回合结束之后）：用上一条动作开始时的牌区 + 两条动作的 move 比
                win_loc, win_out = getattr(self, "_prev_hand_win", (before_loc, []))
                self._prev_hand_win = (before_loc, hand_out)
                self.option_diffs += self._check_my_options(e)      # 诊断用，不进比对结果（推断修不了，会挡住后面的搜索）
                d = self._check_my_created(e) + self._check_my_draws(draws, before_loc) + self._check_my_hand_out(win_out + hand_out, win_loc) + self._check_damage(pos, done, before_def) + self._check_pins(e, before_pin)
                if a.get("act") == "play":
                    d += self._check_played_stats(pos, done, a)
                if d:
                    out.append((idx, "play", d))
                    if on_state:
                        on_state(out[-1])
            elif e["type"] == "state" and started:
                d = self.diff_visible(e)
                self._fix_my_hand_slots(e)
                out.append((getattr(self, "last_idx", None), e.get("turn"), d))
                if on_state:
                    on_state(out[-1])
        return out

    def _fix_my_hand_slots(self, st):
        """state 事件里我方手牌的位置号（2026-11-27 起的记录才有）：手牌与模拟器一致时按它改 locationNumber。
        调度换进来的牌占哪个位置由服务器给（记录里推不出），“最左 / 最右的手牌”类效果（军司令部）跟着它（SIMULATOR 3.5）"""
        want = {c["id"]: c["slot"] for c in (st.get("me") or {}).get("hand") or [] if isinstance(c.get("slot"), int)}
        if not want:
            return
        hand_loc = 3 if self.side_enum["me"] == 1 else 4
        have = {cid: o for cid, o in self.sim_cards().items() if o.props.get("Location") == hand_loc}
        if set(have) != set(want):
            return
        for cid, o in have.items():
            o.props["locationNumber"] = want[cid]

    def _check_my_draws(self, draws, before_loc):
        """这条动作里我方从牌库拿走的牌（记录的 move，可见）与模拟器不同：多半是按条件随机找牌（“从牌库随机抽一张命令”），
        候选顺序跟着隐藏的建卡顺序。返回手牌分歧（记录有 X / 模拟器多了 Y），供 search_order 对调 X、Y"""
        deck_loc = 1 if self.side_enum["me"] == 1 else 2
        sim = self.sim_cards()
        got = [cid for cid, o in sim.items() if before_loc.get(cid) == deck_loc and o.props.get("Location") != deck_loc]
        want = [i for i in draws if before_loc.get(i) == deck_loc]
        if set(got) == set(want):
            return []
        return [("me", "hand", x, self.names.get(x), None) for x in want if x not in got] + \
               [("me", "hand", y, None, sim[y].props.get("Name")) for y in got if y not in want]

    def _check_my_options(self, e):
        """我方子动作 SelectCardToDrawPending（开发 / 选牌的候选项，可见）与模拟器待选队列里同一张来源卡的候选不同：
        候选多来自静态卡池的随机抽取，不同多半是随机流已错开或候选池过滤不对（诊断用，不参与推断）"""
        want = [(s.get("cardBeingPlayed"), s.get("spawnCards") or "") for s in e.get("subs") or []
                if s.get("name") == "SelectCardToDrawPending"]
        if not want:
            return []
        got = {}
        for item in self.om.props.get("SelectCardToDrawPendingQueue") or []:
            vals = {v.get("Name"): v for v in item.get("Values") or []}
            src = vals.get("cardBeingPlayed", {}).get("Value")
            txt = (vals.get("spawnCards") or {}).get("Text") or ""
            got.setdefault(src, []).append(txt)
        out = []
        for src, txt in want:
            if src in got and txt not in got[src]:
                out.append(("me", "options", src, txt, got[src]))
        return out

    def _check_my_created(self, e):
        """我方子动作 CreateNonVisualCard（生成了什么，可见）与模拟器生成的卡名不同：从对方牌库随机复制（巨人计算机
        “复制对方牌库里 3 张随机命令”）时，候选是对方牌库里的牌、按牌库顺序——隐藏的。返回
        (方, "created", id, 记录的卡名, 模拟器的卡名, [(X, Y) …])：X 是对方牌库里叫记录卡名的牌、Y 是叫模拟器卡名的，
        供 search_order 对调两张的初始牌库位置"""
        want = {s.get("cardID"): s.get("card_type") for s in e.get("subs") or []
                if s.get("name") == "CreateNonVisualCard" and s.get("side") == self.R.local_side}
        if not want:
            return []
        sim = self.sim_cards()
        deck_loc = 1 if self.side_enum["opp"] == 1 else 2
        opp_deck = [cid for cid, o in sim.items() if o.props.get("side") == self.side_enum["opp"] and cid < 1000
                    and o.props.get("Location") in (deck_loc, deck_loc + 2)]
        out = []
        for cid, n in want.items():
            got = sim[cid].props.get("Name") if cid in sim else None
            if got == n or got is None:
                continue
            xs = [x for x in opp_deck if sim[x].props.get("Name") == n]
            ys = [y for y in opp_deck if sim[y].props.get("Name") == got]
            out.append(("me", "created", cid, n, got, [(x, y) for x in xs for y in ys]))
        return out

    def _check_my_hand_out(self, hand_out, before_loc):
        """这条动作里离开我方手牌的牌（记录的 move，可见）与模拟器不同：多半是随机选我方手牌（对方“军情五处”把一张
        洗回牌库、随机弃牌），候选顺序跟着隐藏的建卡顺序。返回手牌分歧（记录走了 X、模拟器走了 Y），供 search_order 对调"""
        hand_loc = 3 if self.side_enum["me"] == 1 else 4
        sim = self.sim_cards()
        got = [cid for cid, o in sim.items() if before_loc.get(cid) == hand_loc and o.props.get("Location") != hand_loc]
        want = [i for i in hand_out if before_loc.get(i) == hand_loc]
        miss = [x for x in want if x not in got]
        extra = [y for y in got if y not in want]
        if not miss or not extra:
            return []
        return [("me", "hand", x, None, self.names.get(x)) for x in miss] + \
               [("me", "hand", y, sim[y].props.get("Name"), None) for y in extra]

    def _check_damage(self, pos, done, before_def):
        """这条动作的防御变化（记录的 hp 事件、被摧毁的卡，可见）与模拟器不同，而且模拟器里变化的是记录里没变的卡：
        多半是随机选目标（雷暴“随机一个敌方单位 5 点伤害”）的候选顺序跟着隐藏的建卡顺序。返回 (方, "damaged", X, [Y …])
        供 search_order 对调 X、Y；只在“记录有 X 变、模拟器变的是别的卡”时报，避免记录漏事件时误报"""
        want, dead = self._outcome_want(pos, done)
        hqs = set((getattr(self, "hq_ids", None) or {}).values())
        # 只比伤害与摧毁，不看总部（总部伤害记录里不一定有 hp 事件）与加防御（记录在 stats 事件里）
        want = {i: d for i, d in want.items() if d < 0 and i not in hqs}
        dead = {i for i in dead if i not in hqs}
        if not want and not dead:
            return []
        sim = self.sim_cards()
        got = {}
        for cid, d0 in before_def.items():
            o = sim.get(cid)
            if o is None or cid in hqs:
                continue
            if o.props.get("Location") not in (5, 6, 7):
                got[cid] = "dead"
            else:
                d1 = self._defense(o)
                if d1 < d0:
                    got[cid] = d1 - d0
        miss = [x for x in set(want) | dead if (x in dead and got.get(x) != "dead") or
                (x not in dead and x in before_def and got.get(x) not in (want[x], "dead"))]
        extra = [y for y in got if y not in want and y not in dead]
        if not miss or not extra:
            return []
        side = {1: "me" if self.side_enum["me"] == 1 else "opp", 2: "me" if self.side_enum["me"] == 2 else "opp"}
        out = []
        for x in sorted(miss):
            ox = sim.get(x)
            ys = [y for y in extra if sim.get(y) is not None and ox is not None and sim[y].props.get("side") == ox.props.get("side")]
            if ys:
                out.append((side.get(ox.props.get("side"), "?"), "damaged", x, sorted(ys)))
        return out

    def _pinned(self):
        """场上被压制的卡（游戏自己的 IsPinned）"""
        out = set()
        for cid, o in self.sim_cards().items():
            if o.props.get("Location") in (5, 6, 7):
                _, outs = self.vm.call(o, "IsPinned")
                if outs and list(outs.values())[-1]:
                    out.add(cid)
        return out

    def _check_pins(self, e, before_pin):
        """我方动作的子动作 PinUnit（压制了谁，可见）与模拟器新压制的卡不同：随机压制（“抵抗”压制随机一个友方单位）的
        候选顺序跟着建卡顺序。返回 (方, "damaged", X, [Y …]) 供 search_order 对调"""
        want = [s.get("cardID") for s in e.get("subs") or [] if s.get("name") == "PinUnit"]
        if not want:
            return []
        got = self._pinned() - before_pin
        miss = [x for x in want if x not in got and x not in before_pin]
        extra = sorted(y for y in got if y not in want)
        if not miss or not extra:
            return []
        sim = self.sim_cards()
        who = lambda cid: "me" if sim.get(cid) is not None and sim[cid].props.get("side") == self.side_enum["me"] else "opp"
        return [(who(x), "damaged", x, [y for y in extra if who(y) == who(x)]) for x in miss]

    def _base_stats(self, o):
        c = self.vm.prog.classes.get((o.props.get("Name") or "") + "_C")
        d = c.defaults if c else {}
        return d.get("attack"), d.get("defense")

    def _check_played_stats(self, pos, done, a):
        """打出的单位：记录（move 的 atk / def）与模拟器的攻防不同，多半是手牌里的加成（“随机一张手牌 +1+1”之类）
        给了别的牌——候选顺序又跟着隐藏的建卡顺序。返回分歧（带候选：模拟器里同一方身上有加成的牌），供 search_order 对调"""
        mv = None
        for f in self.R.ev[pos + 1:]:
            if f["type"] == "action" and f.get("idx") not in done:
                break
            if f["type"] == "move" and f.get("action") == "play" and f.get("id") == a["id"] and f.get("atk") is not None:
                mv = f
        sim = self.sim_cards()
        o = sim.get(a["id"])
        if mv is None or o is None:
            return []
        got = (o.props.get("maxAttack"), o.props.get("maxDefense"))
        if (mv["atk"], mv["def"]) == got:
            return []
        side = o.props.get("side")
        buffed = []
        for cid, c in sim.items():
            if cid == a["id"] or c.props.get("side") != side or cid >= 1000:
                continue
            ba, bd = self._base_stats(c)
            if ba is not None and (c.props.get("maxAttack"), c.props.get("maxDefense")) not in ((ba, bd), (0, 0)):
                buffed.append(cid)
        return [(a.get("side"), "played", a["id"], a.get("card"), "stats", (mv["atk"], mv["def"]), got, buffed)]

    def _fix_opp_burn(self, burned, before_loc):
        """对方手牌已满、抽到的牌直接进弃牌堆（记录的 discard_from_deck 给出是哪张）。一条动作里抽几张时，烧的是第几张
        记录看不出来（run 只把它挪到牌库顶），模拟器可能烧了另一张：动作之后把模拟器这条动作里从牌库进弃牌堆、
        记录里没烧的那张与记录烧的那张对调位置（两张都没公开过，对调不影响可见信息）"""
        deck_loc = 1 if self.side_enum["opp"] == 1 else 2
        sim = self.sim_cards()
        wrong = [cid for cid, o in sim.items() if before_loc.get(cid) == deck_loc and o.props.get("Location") == 8
                 and cid not in burned and o.props.get("side") == self.side_enum["opp"]]
        for y in burned:
            oy = sim.get(y)
            if oy is None or oy.props.get("Location") == 8 or not wrong:
                continue
            x = wrong.pop(0)
            ox = sim[x]
            for k in ("Location", "locationNumber"):
                ox.props[k], oy.props[k] = oy.props.get(k), ox.props.get(k)
            key = self._deck_key("opp")
            self.w.gs.props[key] = [x if d == y else d for d in self.w.gs.props.get(key) or []]
            self.repairs.append(("burn", y, x))

    def _opp_hand_ids(self):
        hand_loc = 3 if self.side_enum["opp"] == 1 else 4
        return {cid for cid, o in self.sim_cards().items()
                if o.props.get("Location") == hand_loc and o.props.get("side") == self.side_enum["opp"]}

    def _check_opp_deck(self, pos, done, before, idx):
        """动作之后对方牌库张数（记录的 opp_hidden）比模拟器多：模拟器里对方多抽了牌（多半是按卡名找牌时找到了
        一张其实早被抽走、没露面的牌）。记下多抽进手牌的 id，search_order 下一轮把它放进开局手牌"""
        rec = None
        for f in self.R.ev[pos + 1:]:
            if f["type"] == "action" and f.get("idx") not in done:
                break
            if f["type"] == "opp_hidden":
                rec = f
        if rec is None or rec.get("deck") is None:
            return
        deck_loc = 1 if self.side_enum["opp"] == 1 else 2
        n = sum(1 for o in self.sim_cards().values() if o.props.get("Location") == deck_loc and o.props.get("side") == self.side_enum["opp"])
        if n < rec["deck"]:
            new = sorted(self._opp_hand_ids() - before)
            self.extra_draws.append((idx, [x for x in new if x < 1000]))

    # ---------------------------------------------------------------- 比对
    def diff_visible(self, st):
        sim = self.sim_cards()
        out = []
        by_side = {"me": self.side_enum["me"], "opp": self.side_enum["opp"]}
        for who, side in by_side.items():
            si = 0 if side == 1 else 1
            have = {z: {} for z in ZONES}
            for cid, o in sim.items():
                if o.props.get("side") != side:
                    continue
                zi = LOC_ZONE.get(o.props.get("Location"))
                if zi is None:
                    continue
                have[ZONES[zi]][cid] = o
            rec = st.get(who) or {}
            for z in ("hq", "frontline"):
                want = {c["id"]: c for c in rec.get(z) or []}
                for cid, c in want.items():
                    o = have[z].get(cid)
                    if o is None:
                        out.append((who, z, cid, c.get("card"), "missing in sim"))
                        continue
                    v = self.card_view(o)
                    for k in ("slot", "atk", "def"):
                        if c.get(k) is not None and c[k] != v[k]:
                            out.append((who, z, cid, c.get("card"), k, c[k], v[k]))
                    if o.props.get("Name") != c.get("card"):
                        out.append((who, z, cid, c.get("card"), "name", o.props.get("Name")))
                for cid in have[z]:
                    if cid not in want:
                        out.append((who, z, cid, have[z][cid].props.get("Name"), "extra in sim"))
            if who == "me":
                want = {c["id"]: c["card"] for c in rec.get("hand") or []}
                got = {cid: o.props.get("Name") for cid, o in have["hand"].items()}
                for cid in set(want) | set(got):
                    if want.get(cid) != got.get(cid):
                        out.append((who, "hand", cid, want.get(cid), got.get(cid)))
            else:
                if rec.get("hand_count") is not None and rec["hand_count"] != len(have["hand"]):
                    out.append((who, "hand_count", rec["hand_count"], len(have["hand"])))
            for k, z in (("deck_count", "deck"), ("discard_count", "discard")):
                if rec.get(k) is not None and rec[k] != len(have[z]):
                    out.append((who, k, rec[k], len(have[z])))
            del si
        return out


def _swap_candidates(diffs, hq_ids=None):
    """第一处分歧里“同一方同一牌区：记录有 X 模拟器没有 / 模拟器多了 Y”的 (X, Y) 对；hq_ids：{"me" / "opp": 总部 id}"""
    miss, extra = {}, {}
    pairs = []
    # 同一方场上有两张以上攻防不对：随机分配（如“暴雨”把 6 点防御随机分给友方目标）的候选顺序跟着建卡顺序，两两对调试
    stat = {}
    for d in diffs:
        if d[1] in ("hq", "frontline") and len(d) == 7 and d[4] in ("atk", "def"):
            stat.setdefault(d[0], [])
            if d[2] not in stat[d[0]]:
                stat[d[0]].append(d[2])
    for who, ids in stat.items():
        pairs += [(ids[i], ids[j]) for i in range(len(ids)) for j in range(i + 1, len(ids))]
        # 总部的防御值不参与比对：随机分配的另一半可能落在总部上，单位与本方总部对调也试
        if hq_ids and hq_ids.get(who) is not None:
            pairs += [(x, hq_ids[who]) for x in ids if x != hq_ids[who]]
    for d in diffs:
        who, z = d[0], d[1]
        if z == "played":
            pairs += [(d[2], y) for y in d[7]]
            continue
        if z == "damaged":                   # 随机选目标打错了：记录的目标 X 与模拟器打到的 Y 对调建卡顺序
            pairs += [(d[2], y) for y in d[3]]
            continue
        if z == "hand" and len(d) == 5:
            (miss if d[4] is None else extra if d[3] is None else {}).setdefault((who, z), []).append(d[2])
        elif z in ("hq", "frontline") and d[-1] in ("missing in sim", "extra in sim"):
            (miss if d[-1] == "missing in sim" else extra).setdefault((who, z), []).append(d[2])
    return pairs + [(x, y) for k in miss for x in miss[k] for y in extra.get(k, [])]


def _score(out):
    """(第一处有分歧的 state 序号, 该处分歧数的相反数)：越大越好"""
    for k, (_, _, d) in enumerate(out):
        if d:
            return (k, -len(d))
    return (len(out), 0)


def search_order(prog, path, session=None, server_config=None, max_iter=12, log=None):
    """反复重放，按第一处分歧推断隐藏信息（见模块说明）：对调建卡顺序，或把模拟器里多抽到的对方牌放进开局手牌。
    返回 (最好的 RecordReplayer, run 的结果, 采用的推断 {"swaps", "opp_in_hand"})"""
    rec = Record(path)
    swaps, in_hand, deck_sw = [], [], []
    best = RecordReplayer(prog, rec, session, server_config, swaps, in_hand, deck_sw)
    best.vm.strict = False
    best_out = best.run()
    tried = set()
    for _ in range(max_iter):
        sc = _score(best_out)
        if sc[0] >= len(best_out):
            break
        diffs = best_out[sc[0]][2]
        improved = False
        cands = [("hand", x) for _, xs in best.extra_draws[:1] for x in xs] + [("swap", p) for p in _swap_candidates(diffs, getattr(best, "hq_ids", None))]
        # 对方打出的单位攻防不对：加成也可能按牌库顺序给（沙利文兄弟号“牌库顶的单位 +1+1”），对调两张的初始牌库位置
        cands += [("deck", (d[2], y)) for d in diffs if d[1] == "played" and d[0] == "opp" for y in d[7]]
        # 我方从对方牌库复制的牌卡名不对：对调对方牌库里两张的初始位置
        cands += [("deck", p) for d in diffs if d[1] == "created" for p in d[5]]
        for kind, c in cands:
            if (kind, c) in tried:
                continue
            tried.add((kind, c))
            s2, h2, d2 = (swaps + [c], in_hand, deck_sw) if kind == "swap" else \
                (swaps, in_hand, deck_sw + [c]) if kind == "deck" else (swaps, in_hand + [c], deck_sw)
            r = RecordReplayer(prog, rec, session, server_config, s2, h2, d2)
            r.vm.strict = False
            out = r.run()
            if log:
                log("try %s %s: %s -> %s" % (kind, c, sc, _score(out)))
            if _score(out) > sc:
                swaps, in_hand, deck_sw = s2, h2, d2
                best, best_out, improved = r, out, True
                break
        if not improved:
            break
    return best, best_out, {"swaps": swaps, "opp_in_hand": in_hand, "deck_swaps": deck_sw}
