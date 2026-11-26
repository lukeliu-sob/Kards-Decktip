"""全卡扫描（B-054 M2）：每张卡在合成局面里实际执行一遍，收集运行时问题。

基准局面（make_base）：第 5 回合、左方行动、双方 24 费 / 12 费用槽；双方总部 + 支援线两个白板步兵，右方占前线一个，
手牌与牌库是白板步兵。每张卡从基准局面深拷贝一份（约 0.2 秒），放进左方手牌，然后：
  出牌（每种目标各试一次，最多 MAX_VARIANTS 种；待选的开发 / 选手牌目标取第一个）→ 回合结束 →
  右方：能攻击这张卡的单位都攻击一次 → 回合结束 → 左方：这张卡能攻击就攻击、能移动就移动 → 再过两个回合。
这张卡打不出时（条件不满足）照样过回合（手牌里的触发）。
记录：Python 异常（附字节码调用链）、运行时缺的原生函数、步数超限、空上下文（UE 的 Accessed None）调用、出牌是否合法。

用法：python sim/tools/card_sweep.py [卡名片段 …] [-j 并行数] [--out 结果.json] [--sample N]
不给卡名时扫全部卡牌类；结果按问题汇总打印。
"""
import collections
import concurrent.futures as cf
import copy
import json
import os
import sys
import time
import traceback

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program               # noqa: E402
from kards_sim.game import Game, HAND_LOC        # noqa: E402
from kards_sim.natives import N                  # noqa: E402
from kards_sim.replay import ReplayBase          # noqa: E402
from kards_sim.world import World, prog_memo     # noqa: E402

DATA = os.environ.get("KARDS_SIM_DATA", os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))
MAX_VARIANTS = 4
STEP_LIMIT = 3_000_000
TEST_ID = 900

FILL_L, FILL_L2, HQ_L = "card_unit_grenadier_245", "card_unit_panzergrenadier", "card_location_berlin"
FILL_R, FILL_R2, HQ_R = "card_unit_grenadier_245_blank", "card_unit_506th_airborne", "card_location_london"


class SweepGame(Game):
    """Game 的合成局面版：不洗牌、按给定牌区建卡"""

    def __init__(self, prog, seed=12345):
        self.w = World(prog, seed, 1)
        self.vm = self.w.vm
        self.vm.strict = False
        self.w.set_session(prog.session, 0)
        self.w.set_server_config(prog.server_config)
        z = [[[] for _ in range(8)] for _ in range(2)]
        z[0][2] = [{"id": 1, "n": HQ_L, "slot": 0}, {"id": 2, "n": FILL_L, "slot": 1}, {"id": 3, "n": FILL_L2, "slot": 2}]
        z[1][2] = [{"id": 41, "n": HQ_R, "slot": 0}, {"id": 42, "n": FILL_R, "slot": 1}, {"id": 43, "n": FILL_R2, "slot": 2}]
        z[1][4] = [{"id": 44, "n": FILL_R, "slot": 0}]
        z[0][0] = [{"id": 4, "n": FILL_L2, "slot": 0}, {"id": 5, "n": FILL_L, "slot": 1}]
        z[1][0] = [{"id": 45, "n": FILL_R2, "slot": 0}, {"id": 46, "n": FILL_R, "slot": 1}, {"id": 47, "n": FILL_R2, "slot": 2}]
        dl = [{"id": 10 + k, "n": FILL_L if k % 2 else FILL_L2, "slot": k} for k in range(12)]
        dr = [{"id": 50 + k, "n": FILL_R if k % 2 else FILL_R2, "slot": k} for k in range(12)]
        st = {"turn": 4, "zones": z, "deck_l": dl, "deck_r": dr}
        self.cards = self.w.load_state(st, World.creation_order(st))
        self.setup_actions()
        self.first, self.turn, self.history = 1, 5, []
        self.w.gs.props["CurrentTurnNumberInBattle"] = 4
        self._do({"type": "XActionStartOfTurn", "data": [["side", -1, "left"]]})
        self.refill()

    def refill(self):
        for side in (1, 2):
            self.vm.call(self.w.gs, "setKreditSlotBySide", side, 12, 0, 0, 0)
            self.vm.call(self.w.gs, "setKreditBySide", side, 24, 0, 0, 0)


class Probe:
    def __init__(self, vm):
        self.nullctx = collections.Counter()
        self.novirt = collections.Counter()
        vm.trace = self.on

    def on(self, ev, d):
        if ev == "nullctx":
            self.nullctx["%s.%s -> %s %s" % d] += 1
        elif ev == "novirt":
            self.novirt["%s.%s" % d] += 1


def _cid(a):
    return int(a["data"][0][2]) if a.get("data") else None


def run_card(base, memo, name):
    g = copy.deepcopy(base, dict(memo))           # memo 每次复制：deepcopy 会往里记已拷贝的对象
    vm = g.vm
    pr = Probe(vm)
    res = {"card": name, "errors": [], "missing": {}, "played": None, "variants": 0, "steps": 0}
    t0, s0 = time.time(), vm.steps
    obj = g.w.create_card(name, TEST_ID, 1, HAND_LOC[1], len(g.cards_at(1, HAND_LOC[1])))
    if obj is None:
        res["errors"].append("create failed")
        return res
    g.cards[TEST_ID] = obj

    def act(a, what):
        try:
            g.step(a)
            g.refill()
            return True
        except Exception as ex:                      # noqa: BLE001
            loc = getattr(ex, "kloc", None) or []
            res["errors"].append("%s: %s: %s @ %s" % (what, type(ex).__name__, str(ex)[:160], " < ".join(loc[:4])))
            if not loc:
                res["errors"][-1] += " | " + traceback.format_exc().strip().splitlines()[-3][:160]
            return False

    def resolve(limit=6):
        for _ in range(limit):
            la = g.legal_actions()
            if not la or la[0]["type"] not in ("XActionCardToDrawSelected", "XActionHandTargetSelected"):
                return
            if not act(la[0], "resolve " + la[0]["type"]):
                return

    try:
        legal = g.legal_actions(1)
    except Exception as ex:                          # noqa: BLE001
        res["errors"].append("legal: %s: %s @ %s" % (type(ex).__name__, str(ex)[:160], " < ".join((getattr(ex, "kloc", None) or [])[:4])))
        legal = []
    plays = [a for a in legal if a["type"] == "XActionPlayCardFromHand" and _cid(a) == TEST_ID]
    seen, variants = set(), []
    for a in plays:
        key = a["data"][2][2]
        if key not in seen:
            seen.add(key); variants.append(a)
    res["played"] = bool(variants)
    res["variants"] = len(variants)
    # 其余目标：各从基准副本单独打一次
    for a in variants[1:MAX_VARIANTS]:
        g2 = copy.deepcopy(g, dict(memo))
        g, g2 = g2, g
        if act(a, "play variant"):
            resolve()
        g = g2
    if variants:
        if act(variants[0], "play"):
            resolve()
    # 过回合：右方攻击这张卡，左方用这张卡攻击 / 移动
    for turn in range(4):
        side = g.active
        for _ in range(6):
            try:
                la = g.legal_actions(side)
            except Exception as ex:                  # noqa: BLE001
                res["errors"].append("legal t%d: %s: %s" % (turn, type(ex).__name__, str(ex)[:160]))
                break
            if la and la[0]["type"] in ("XActionCardToDrawSelected", "XActionHandTargetSelected"):
                act(la[0], "resolve"); continue
            if side == 2:
                pick = next((a for a in la if a["type"] == "XActionAttackCard" and int(a["data"][1][2]) == TEST_ID), None)
            else:
                pick = next((a for a in la if a["type"] in ("XActionAttackCard", "XActionMoveCardToLine") and _cid(a) == TEST_ID), None)
            if pick is None or not act(pick, "t%d %s" % (turn, pick["type"])):
                break
        act({"type": "XActionEndOfTurn", "data": [["side", -1, g._lr(side)], ["reason", -1, "endTurnButton"]]}, "t%d end turn" % turn)
    res["missing"] = dict(vm.missing)
    res["nullctx"] = dict(pr.nullctx.most_common(12))
    res["steps"] = vm.steps - s0
    res["secs"] = round(time.time() - t0, 2)
    return res


_BASE = None


def _init():
    global _BASE
    prog = Program(DATA)
    _BASE = (SweepGame(prog), prog_memo(prog), prog)


def _work(name):
    if _BASE is None:
        _init()
    base, memo, _ = _BASE
    try:
        return run_card(base, memo, name)
    except Exception as ex:                          # noqa: BLE001
        return {"card": name, "errors": ["harness: %s: %s" % (type(ex).__name__, ex)], "missing": {}}


def all_cards(prog):
    return sorted(cn[:-2] for cn, c in prog.classes.items()
                  if cn.startswith("card_") and cn.endswith("_C") and not c.native and "Name" in c.defaults and c.defaults.get("Type") != 1)


def main():
    args = sys.argv[1:]
    jobs, out, sample = 1, None, None
    if "-j" in args:
        k = args.index("-j"); jobs = int(args[k + 1]); del args[k:k + 2]
    if "--out" in args:
        k = args.index("--out"); out = args[k + 1]; del args[k:k + 2]
    if "--sample" in args:
        k = args.index("--sample"); sample = int(args[k + 1]); del args[k:k + 2]
    prog = Program(DATA)
    names = all_cards(prog)
    if args:
        names = [n for n in names if any(a in n for a in args)]
    if sample:
        names = names[::max(1, len(names) // sample)][:sample]
    t0 = time.time()
    results = []
    if jobs > 1:
        with cf.ProcessPoolExecutor(jobs, initializer=_init) as ex:
            for r in ex.map(_work, names, chunksize=4):
                results.append(r)
                if len(results) % 50 == 0:
                    print("  %d / %d  %.0fs" % (len(results), len(names), time.time() - t0), flush=True)
    else:
        for n in names:
            results.append(_work(n))
    err = [r for r in results if r.get("errors")]
    miss = collections.Counter()
    miss_cards = collections.defaultdict(set)
    errs = collections.Counter()
    for r in results:
        for k in r.get("missing") or {}:
            miss[k] += 1; miss_cards[k].add(r["card"])
        for e in r.get("errors") or []:
            errs[e.split(" @ ")[0].split(": ", 1)[-1][:120]] += 1
    print("cards %d, with errors %d, unplayable %d, %.0fs" % (len(results), len(err),
          sum(1 for r in results if r.get("played") is False), time.time() - t0))
    print("missing natives:")
    for k, n in miss.most_common(60):
        print("  %4d  %s  e.g. %s" % (n, k, sorted(miss_cards[k])[0]))
    print("errors:")
    for k, n in errs.most_common(40):
        print("  %4d  %s" % (n, k))
    if out:
        with open(out, "w", encoding="utf-8") as fp:
            json.dump(results, fp, ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
