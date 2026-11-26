"""用普通对局记录（live/matches/*.jsonl）重放一局，打印每条回合开始局面的可见分歧。docs/SIMULATOR.md 第 3 节。

用法：python sim/tools/record_run.py <对局记录.jsonl> [--session <另一份 --dump-sim-data 导出>] [--no-search]
--no-search：不推断建卡顺序（只按初始的确定化跑一遍）
"""
import json
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program                       # noqa: E402
from kards_sim.record_replay import RecordReplayer, search_order       # noqa: E402


def main():
    args = sys.argv[1:]
    session = cfg = None
    if "--session" in args:
        k = args.index("--session")
        with open(args[k + 1], encoding="utf-8") as fp:
            d = json.load(fp)
        session, cfg = d.get("session"), d.get("server_config")
        del args[k:k + 2]
    prog = Program(os.environ.get("KARDS_SIM_DATA", os.path.join(ROOT, "app_cpp", "live", "sim_data.json")))
    n = int(os.environ.get("REPLAY_DIFFS", "6"))
    try:
        run(prog, args, session, cfg, n)
    except Exception as ex:                       # noqa: BLE001
        print("ERROR %s: %s @ %s" % (type(ex).__name__, ex, " <- ".join(getattr(ex, "kloc", [])[:8])))
        raise


def run(prog, args, session, cfg, n):
    if "--no-search" in args:
        args.remove("--no-search")
        r = RecordReplayer(prog, args[0], session, cfg)
        r.vm.strict = False
        out, swaps = r.run(), []
    else:
        r, out, swaps = search_order(prog, args[0], session, cfg, log=print)
    for idx, turn, diffs in out:
        print("after #%s  %s %s  diffs=%d" % (idx, "state turn" if turn != "play" else "played", "" if turn == "play" else turn, len(diffs)))
        for d in diffs[:n]:
            print("     ", d)
    print("order swaps:", swaps.get("swaps", swaps) if isinstance(swaps, dict) else swaps)
    if isinstance(swaps, dict) and swaps.get("opp_in_hand"):
        print("opp in hand:", swaps["opp_in_hand"])
    if getattr(r, "shuffle_checks", None):
        print("shuffles (idx, pre known, same):", r.shuffle_checks)
    if getattr(r, "option_diffs", None):
        print("option diffs:", len(r.option_diffs), [d[2:4] for d in r.option_diffs[:3]])
    ok = sum(1 for _, _, d in out if not d)
    if r.error:
        print("stopped at action:", r.error)
    print("states: %d, clean: %d, repairs: %d, gaps: %s" % (len(out), ok, len(r.repairs), r.gaps))


if __name__ == "__main__":
    main()
