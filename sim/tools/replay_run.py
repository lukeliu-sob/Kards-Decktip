"""逐条重放一局研究记录，打印每条动作后的分歧（局面、随机流步数）。用法：python sim/tools/replay_run.py <simtrace.jsonl> [动作数]"""
import collections
import json
import os
import sys
import traceback

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program          # noqa: E402
from kards_sim.replay import Replayer       # noqa: E402
from kards_sim.rng import steps_between     # noqa: E402


def main():
    limit = int(sys.argv[2]) if len(sys.argv) > 2 else 10
    prog = Program(os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))
    r = Replayer(prog, sys.argv[1])
    r.vm.strict = False
    novirt = collections.Counter()
    r.vm.trace = lambda k, d: novirt.update([d]) if k == "novirt" else None
    print("setup diffs:", r.diff_state(r.ev[r.start])[:5])
    evs = r.ev
    n = 0
    for i, e in enumerate(evs):
        if e["ev"] != "action" or i < r.start or e["a"]["type"] == "XStartOfGame":
            continue
        a = e["a"]
        n += 1
        if n > limit:
            break
        before = set(r.vm.missing)
        steps0 = r.vm.steps
        synced = 0
        try:
            name, fn, st, diffs, synced = r.step(i)
            err = ""
        except Exception as ex:                  # noqa: BLE001
            name, fn, err = a["type"], "?", "%s: %s @ %s" % (type(ex).__name__, ex, " <- ".join(getattr(ex, "kloc", [])[:6]))
            st = None
            for x in evs[i + 1:]:
                if x["ev"] == "action":
                    break
                if x["ev"] == "state":
                    st = x
            diffs = r.diff_state(st) if st else []
        if synced:
            print("      (mulligan sync: %d cards)" % synced)
        want_step = steps_between(r.match_id, st["seed"]) if st else None
        print("#%d %-26s via %-40s vm_steps=%-7d rng sim=%s rec=%s diffs=%d %s" % (
            a["idx"], name, fn, r.vm.steps - steps0, r.rng_step(), want_step, len(diffs), err))
        for d in diffs[:int(os.environ.get("REPLAY_DIFFS", "6"))]:
            print("     ", d)
        new = set(r.vm.missing) - before
        if new:
            print("      missing:", sorted(new))
    print("all missing:", sorted(r.vm.missing.items(), key=lambda kv: -kv[1])[:30])
    print("novirt:", novirt.most_common(15))


if __name__ == "__main__":
    main()
