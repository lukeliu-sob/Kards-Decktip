"""虚拟机冒烟测试：python -m unittest discover -s sim/tests（需要 app_cpp/live/sim_data.json，没有时跳过）"""
import os
import sys
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))
DATA = os.environ.get("KARDS_SIM_DATA", os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))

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

    def test_decode_all_rule_functions(self):
        bad = []
        for cn in ("BP_CardFunctions_C", "BP_GameState_Battle_C", "BP_OnlineMatch_C"):
            for f in prog().classes[cn].funcs.values():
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


if __name__ == "__main__":
    unittest.main()
