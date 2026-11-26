"""批量用普通对局记录重放（record_run.py），汇总每局：回合开始局面一致几条、第一处分歧、推断的建卡顺序对调、对方手牌对调、缺口。

只跑能重放的记录：schema 3、header 有 match_id（随机流种子；2026-11-17 晚之前的记录没有）、游戏版本与导出相同、
有 state / mulligan / opp_deck（对方完整卡组）、从第 1 回合开始记录。
用法：python sim/tools/record_all.py [记录目录（默认 app_cpp/live/matches）] [-j 并行数] [--out 汇总.json]
"""
import concurrent.futures as cf
import glob
import json
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))


def eligible(path, build):
    ev = []
    with open(path, encoding="utf-8") as fp:
        for ln in fp:
            try:
                ev.append(json.loads(ln))
            except ValueError:
                pass
    h = next((e for e in ev if e.get("type") == "header"), {})
    types = {e.get("type") for e in ev}
    if h.get("schema") != 3 or (build and h.get("game_build") != build) or h.get("joined_turn", 1) != 1 or not h.get("match_id"):
        return None
    if not {"state", "mulligan", "opp_deck"} <= types:
        return None
    return (h.get("mode") or {}).get("name")


def run_one(path):
    p = subprocess.run([sys.executable, os.path.join(ROOT, "sim", "tools", "record_run.py"), path], capture_output=True,
                       text=True, encoding="utf-8", env=dict(os.environ, PYTHONIOENCODING="utf-8", REPLAY_DIFFS="3"))
    lines = p.stdout.splitlines()
    res = {"file": os.path.basename(path), "exit": p.returncode}
    m = next((re.match(r"states: (\d+), clean: (\d+), repairs: (\d+), gaps: (.*)", ln) for ln in lines if ln.startswith("states:")), None)
    if m:
        res.update(states=int(m.group(1)), clean=int(m.group(2)), repairs=int(m.group(3)), gaps=m.group(4))
    od = next((ln for ln in lines if ln.startswith("option diffs:")), "")
    res["option_diffs"] = int(od.split()[2]) if od else 0
    sh = next((ln for ln in lines if ln.startswith("shuffles")), "")
    res["shuffle_bad"] = sh.count("True, False)")
    sw = next((ln for ln in lines if ln.startswith("order swaps:")), "")
    res["swaps"] = sw[len("order swaps: "):]
    for k, ln in enumerate(lines):
        if ln.startswith("after #") and not ln.endswith("diffs=0"):
            res["first"] = ln.strip()
            res["first_diffs"] = [x.strip() for x in lines[k + 1:k + 4] if x.startswith("      ")]
            break
    if p.returncode:
        res["error"] = (p.stderr or p.stdout)[-800:]
    return res


def main():
    args = sys.argv[1:]
    jobs, out = 6, None
    if "-j" in args:
        k = args.index("-j"); jobs = int(args[k + 1]); del args[k:k + 2]
    if "--out" in args:
        k = args.index("--out"); out = args[k + 1]; del args[k:k + 2]
    d = args[0] if args else os.path.join(ROOT, "app_cpp", "live", "matches")
    data = os.environ.get("KARDS_SIM_DATA", os.path.join(ROOT, "app_cpp", "live", "sim_data.json"))
    build = None
    sim_trace = sorted(glob.glob(os.path.join(ROOT, "app_cpp", "live", "simtrace", "*.jsonl")))
    if sim_trace:                                    # 导出对应的游戏版本：取研究记录 header（没有时不按版本筛）
        with open(sim_trace[-1], encoding="utf-8") as fp:
            build = json.loads(fp.readline()).get("game_build")
    files = [(p, eligible(p, build)) for p in sorted(glob.glob(os.path.join(d, "*.jsonl")))]
    files = [(p, m) for p, m in files if m is not None or False]
    print("%d records (game_build %s, data %s)" % (len(files), build, os.path.basename(data)))
    results = []
    with cf.ThreadPoolExecutor(jobs) as ex:
        for r, (p, mode) in zip(ex.map(run_one, [p for p, _ in files]), files):
            r["mode"] = mode
            results.append(r)
            print("%-24s %-10s states %3s clean %3s  swaps %-14s repairs %s gaps %s opt %s shuf %s  %s" % (
                r["file"], mode, r.get("states"), r.get("clean"), r.get("swaps"), r.get("repairs"), r.get("gaps"),
                r.get("option_diffs"), r.get("shuffle_bad"),
                r.get("first", "") if r["exit"] == 0 else "ERROR"), flush=True)
    full = sum(1 for r in results if r.get("states") and r.get("clean") == r.get("states"))
    st = sum(r.get("states") or 0 for r in results)
    cl = sum(r.get("clean") or 0 for r in results)
    print("full matches %d / %d; clean states %d / %d" % (full, len(results), cl, st))
    if out:
        with open(out, "w", encoding="utf-8") as fp:
            json.dump(results, fp, ensure_ascii=False, indent=1)


if __name__ == "__main__":
    main()
