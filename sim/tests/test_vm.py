"""虚拟机冒烟测试：python -m unittest discover -s sim/tests（需要 app_cpp/live/sim_data.json，没有时跳过）"""
import os
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))
DATA = os.environ.get("KARDS_SIM_DATA", os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))
# 静态卡库顺序（B-084，SIMULATOR 3.4）：2026-11-27 之前的研究记录里没有，用 live/static_order 里最新的一份（同一游戏版本跨启动不变）
_SO_DIR = os.path.join(ROOT, "app_cpp", "live", "static_order")
if "KARDS_SIM_STATIC_ORDER" not in os.environ and os.path.isdir(_SO_DIR):
    _so = sorted((os.path.join(_SO_DIR, f) for f in os.listdir(_SO_DIR) if f.endswith(".json")), key=os.path.getmtime)
    if _so:
        os.environ["KARDS_SIM_STATIC_ORDER"] = _so[-1]

from kards_sim.rng import RandomStream, steps_between   # noqa: E402

_prog = None


def prog():
    global _prog
    if _prog is None:
        from kards_sim.data import Program
        _prog = Program(DATA)
    return _prog


class RngTest(unittest.TestCase):
    def test_lcg_matches_live_samples(self):
        # 2026-11-19 实测：InitialSeed = match_id = 1346269535，若干秒后 Seed = -1663699005，是第 4 步
        self.assertEqual(steps_between(1346269535, -1663699005), 4)
        r = RandomStream(1346269535)
        for _ in range(4):
            r.mutate()
        self.assertEqual(r.seed, -1663699005)


@unittest.skipUnless(os.path.exists(DATA), "no sim_data.json")
class VMTest(unittest.TestCase):
    def setUp(self):
        from kards_sim.vm import VM
        from kards_sim.natives import N
        self.vm = VM(prog(), N)

    def test_decode_all_functions(self):
        bad = []
        for cn, c in prog().classes.items():
            for f in c.funcs.values():
                try:
                    f.code
                except Exception as ex:   # noqa: BLE001
                    bad.append((cn, f.name, str(ex)))
        self.assertEqual(bad, [])

    def test_random_int_from_range_with_stream(self):
        cf = self.vm.new("BP_CardFunctions_C")
        self.vm.call(cf, "SetRandomStreamByMatchID", 1346269535)
        self.assertEqual(cf.props["cardsRandomStream"], {"InitialSeed": 1346269535, "Seed": 1346269535})
        ref = RandomStream(1346269535)
        for _ in range(20):
            got, outs = self.vm.call(cf, "RandomIntFromRangeWithStream", 0, 9)
            n = ref.rand_range(1, 10)
            for _ in range(n):
                ref.rand_range(0, 1)
            want = ref.rand_range(0, 9)
            self.assertEqual(outs["randomResult"], want)
            self.assertEqual(cf.props["cardsRandomStream"]["Seed"], ref.seed)

    def test_card_defaults(self):
        c = self.vm.new("card_unit_routed_troops_C")
        self.assertEqual((c.props["Name"], c.props["attack"], c.props["defense"], c.props["kredits"]),
                         ("card_unit_routed_troops", 1, 1, 1))

    def test_enum_names_from_sim_data(self):
        from kards_sim.card_natives import _enum_name
        from kards_sim.vm import ObjRef
        self.assertEqual(_enum_name(self.vm, None, {"Enum": ObjRef("/Script/Kards.ESideEnum"), "EnumeratorValue": 1, "ReturnValue": ""}), "left")
        self.assertEqual(_enum_name(self.vm, None, {"Enum": ObjRef("/Script/Kards.EFactionEnum"), "EnumeratorValue": 4, "ReturnValue": ""}), "Soviet")
        self.assertEqual(_enum_name(self.vm, None, {"Enum": ObjRef("/Script/Kards.ENoSuchEnum"), "EnumeratorValue": 0, "ReturnValue": ""}), "")
        self.assertEqual(self.vm.missing.get("enum:ENoSuchEnum"), 1)


    def test_card_natives(self):
        vm = self.vm
        c = vm.new("card_unit_routed_troops_C")
        c.props.update(Location=7, side=1, maxDefense=1)     # maxDefense 运行时才赋值，类默认对象里是 0
        out = lambda name, *a: list(vm.call(c, name, *a)[1].values())[-1]   # noqa: E731  判断函数的结果在最后一个输出参数
        vm.call(c, "InitializeEncryption")
        self.assertTrue(out("IsUnit"))
        self.assertTrue(out("IsLocatedOnBoard"))
        self.assertEqual(out("GetOppositeSide"), 2)
        self.assertEqual(out("getTotalAttack"), 1)
        self.assertFalse(out("IsDamaged"))
        vm.call(c, "setAndEncryptDefense", 0, 3, 5, 0)
        self.assertTrue(out("IsDamaged"))
        self.assertEqual(out("getTotalDefense"), 0)


    def test_world_create_card(self):
        from kards_sim.world import World
        w = World(prog(), 1346269535, 1)
        c = w.create_card("card_unit_routed_troops", 7, 1, 3, 0)
        self.assertIsNotNone(c)
        self.assertEqual((c.props["CardID"], c.props["side"], c.props["Location"], c.props["maxDefense"]), (7, 1, 3, 1))
        self.assertIs(c.props["cardFunction"], w.cf)
        found = w.vm.call(w.gs, "FetchCardFromCardID", 7)[1]
        self.assertIs(next(iter(found.values())), c)

    def test_card_reserved_by_session(self):
        # IsCardReserved：会话里最近一次已生效的轮换优先，没命中才看卡面 isReserved（docs/SIMULATOR.md 1.7）
        from kards_sim.world import World, UNIX_EPOCH_TICKS
        w = World(prog(), 1346269535, 1)
        util = w.vm.new("UtilityFunctions_C", register=False)

        def reserved(name):
            return next(iter(w.vm.call(util, "IsCardReserved", name, w.o["logic"])[1].values()))
        res = [n for n, c in sorted(prog().classes.items()) if n.startswith("card_") and c.defaults.get("isReserved") is True]
        free = [n for n, c in sorted(prog().classes.items()) if n.startswith("card_") and c.defaults.get("Name") and not c.defaults.get("isReserved")]
        a, b = res[0][:-2], free[0][:-2]
        self.assertTrue(reserved(a))
        self.assertFalse(reserved(b))
        day = 864_000_000_000
        t0 = UNIX_EPOCH_TICKS + 1_763_500_000_000 * 10_000
        w.set_session({"cards_reserve_changes": [
            {"activation_date": {"Ticks": t0 - day}, "to_be_reserved": [b], "coming_back": [a]},
            {"activation_date": {"Ticks": t0 + day}, "to_be_reserved": [a], "coming_back": [b]},   # 还没生效
        ]}, 1_763_500_000_000)
        self.assertFalse(reserved(a))
        self.assertTrue(reserved(b))



# 第二局（1346290730）的候选池要用服务器配置（系列上线日期）与会话的卡池轮换计划：2026-11-19 的研究记录 header 里还没有，
# 用 sim_data.json 里导出时的（同一游戏版本）
TRACES = {mid: os.path.join(ROOT, "app_cpp", "live", "simtrace", mid + ".jsonl")
          for mid in ("1346285245", "1346290730", "1346295327", "1346300424", "1346304015")}


@unittest.skipUnless(os.path.exists(DATA), "no sim_data.json")
class ReplayTest(unittest.TestCase):
    """研究记录（本地，含隐藏信息，不入库）：2026-11-19 的五局整局重放，每条动作之后局面应与记录逐张卡一致"""

    def _replay(self, path):
        from kards_sim.replay import Replayer
        r = Replayer(prog(), path)
        r.vm.strict = False
        n = 0
        for i, e in enumerate(r.ev):
            if e["ev"] != "action" or i < r.start or e["a"]["type"] == "XStartOfGame":
                continue
            _, _, _, diffs, _ = r.step(i)
            self.assertEqual(diffs, [], "action #%d" % e["a"]["idx"])
            n += 1
        return n

    def test_full_matches(self):
        done = 0
        for mid, path in TRACES.items():
            if os.path.exists(path):
                with self.subTest(match=mid):
                    self.assertGreater(self._replay(path), 50)
                    done += 1
        if not done:
            self.skipTest("no research traces")


RECORDS = [os.path.join(ROOT, "app_cpp", "live", "matches", f + ".jsonl") for f in
           ("20261119-101629", "20261119-102308", "20261119-102851", "20261119-103511", "20261119-103936")]


@unittest.skipUnless(os.path.exists(DATA), "no sim_data.json")
class RecordReplayTest(unittest.TestCase):
    """普通对局记录（只有可见信息，确定化 + 推断隐藏顺序）：上面五局对应的对局记录，每条回合开始局面的可见部分应一致"""

    def test_records(self):
        from kards_sim.record_replay import search_order
        done = 0
        for path in RECORDS:
            if not os.path.exists(path):
                continue
            with self.subTest(record=os.path.basename(path)):
                r, out, _ = search_order(prog(), path)
                self.assertIsNone(r.error)
                self.assertGreater(len(out), 10)
                self.assertEqual([x for x in out if x[2]], [])
                done += 1
        if not done:
            self.skipTest("no match records")


@unittest.skipUnless(os.path.exists(DATA), "no sim_data.json")
class GameTest(unittest.TestCase):
    """自我对局接口：研究记录里本地玩家的每条动作都在当时的合法动作里；随机对随机能下完一局"""

    def test_real_actions_are_legal(self):
        path = TRACES["1346295327"]
        if not os.path.exists(path):
            self.skipTest("no research trace")
        sys.path.insert(0, os.path.join(ROOT, "sim", "tools"))
        import legal_check
        from kards_sim.game import legal_for
        from kards_sim.replay import Replayer
        r = Replayer(prog(), path)
        r.vm.strict = False
        n = 0
        for i, e in enumerate(r.ev):
            if e["ev"] != "action" or i < r.start or e["a"]["type"] == "XStartOfGame":
                continue
            a = e["a"]
            name = a["type"] if len(a["type"]) > 3 else r.full_name(a["type"])
            if a.get("aid") == -1 and legal_check.KEYS.get(name) is not None:
                units = {str(c) for c, o in r.sim_cards().items() if o.props.get("Type") in (3, 4, 5, 6, 7, 8, 9, 10)}
                side = legal_check.side_of(r, a, name)
                legal = {legal_check.key(x["type"], x["data"], units) for x in legal_for(r, side)}
                self.assertIn(legal_check.key(name, a["data"], units), legal, "action #%d" % a["idx"])
                n += 1
            r.step(i)
        self.assertGreater(n, 20)

    def test_random_game_finishes(self):
        import json
        import random
        from kards_sim.game import Game
        path = TRACES["1346295327"]
        if not os.path.exists(path):
            self.skipTest("no research trace")
        with open(path, encoding="utf-8") as fp:
            st = next(e for e in map(json.loads, fp) if e["ev"] == "state")
        decks = [[c["n"] for c in st["zones"][si][2]] + [c["n"] for c in st["zones"][si][0]] + [c["n"] for c in st["deck_l" if si == 0 else "deck_r"]]
                 for si in (0, 1)]
        g = Game(prog(), decks[0], decks[1], seed=12345)
        rnd = random.Random(1)
        w = 0
        for _ in range(600):
            acts = g.legal_actions()
            a = rnd.choice(acts[1:]) if len(acts) > 1 and rnd.random() < 0.85 else acts[0]
            w = g.step(a)
            if w:
                break
        self.assertIn(w, (1, 2))


if __name__ == "__main__":
    unittest.main()
