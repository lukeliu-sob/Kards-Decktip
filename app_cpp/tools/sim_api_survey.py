"""离线模拟器调研（docs/SIMULATOR.md 第 2 节）：统计卡牌蓝图字节码调用的外部函数，评估“解释执行游戏字节码”路线的工作量。

用法：
  python app_cpp/tools/sim_api_survey.py app_cpp/live/card_data.json [funcs 目录]

  card_data.json   KardsTip.exe --dump-card-data 的导出（只含 card_* 类）
  funcs 目录        可选：放 funcs_<类名>.txt，每个是 `KardsTip.exe --diag-script <类名>` 输出里不缩进的行
                   （“Function 名字 script@+96 len=N”）。给了就按“蓝图实现（len>0，可解释执行）/ 原生（len=0）”给游戏接口分类。
                   docs/SIMULATOR.md 用的是 BP_Logic_C、BP_CardFunctions_C、BaseCardObject、BP_GameState_Battle_C、
                   FunctionLibrary、BP_OnlineMatch_C 六个类。

输出：能反汇编的函数比例、按所属类分组的被调函数、游戏接口（排除卡牌自己的函数与 UE 通用库）的覆盖曲线与实现方式。
"""
import collections
import glob
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kismet  # noqa: E402


def main() -> None:
    if len(sys.argv) < 2:
        print(__doc__)
        sys.exit(1)
    d = json.load(open(sys.argv[1], encoding="utf-8"))
    funcs_dir = sys.argv[2] if len(sys.argv) > 2 else None
    sym = {int(k, 16): v for k, v in d["sym"].items()}
    owners_of = collections.defaultdict(set)          # 函数短名 → 所属类（符号表里有的）
    for v in sym.values():
        if v.startswith("Function "):
            owners_of[kismet.short(v)].add(v.split(" ", 1)[1].rsplit(".", 1)[0])
    local_funcs = {fn for c in d["classes"].values() for fn in c["funcs"]}

    calls = collections.Counter()
    cards_using = collections.defaultdict(set)
    failures = collections.Counter()
    nfunc = nok = 0

    def walk(e, cls):
        if isinstance(e, tuple):
            if e and e[0] == "call":
                calls[e[1]] += 1
                cards_using[e[1]].add(cls)
            for x in e[1:]:
                walk(x, cls)
        elif isinstance(e, list):
            for x in e:
                walk(x, cls)

    for cls, c in d["classes"].items():
        for f in c["funcs"].values():
            nfunc += 1
            try:
                st = kismet.decode(f["hex"], {int(k): v for k, v in f["names"].items()}, sym)
            except kismet.KismetError as ex:
                failures[str(ex).split(" at ")[0]] += 1
                continue
            nok += 1
            for _, s in st:
                walk(s, cls)

    def owner(n):
        if n in local_funcs and n not in owners_of:
            return "(卡牌自己的函数)"
        return "/".join(sorted(owners_of.get(n, {"(虚函数调用，符号表里没有)"})))

    print("能反汇编的函数 %d / %d，失败：%s" % (nok, nfunc, failures.most_common(5)))
    print("不同的被调函数：%d" % len(calls))
    by_owner = collections.defaultdict(list)
    for n, k in calls.items():
        by_owner[owner(n)].append((k, len(cards_using[n]), n))
    for o, lst in sorted(by_owner.items(), key=lambda kv: -sum(x[0] for x in kv[1]))[:12]:
        lst.sort(reverse=True)
        print("\n== %s：%d 个函数，%d 次调用" % (o, len(lst), sum(x[0] for x in lst)))
        for k, nc, n in lst[:12]:
            print("   %6d 次 %5d 张卡  %s" % (k, nc, n))

    # 游戏接口：排除卡牌自己的函数、UE 通用库（Kismet* / Blueprint*）、单张卡的 ExecuteUbergraph
    def is_api(n):
        o = owner(n)
        return not (o == "(卡牌自己的函数)" or o.startswith("card_") or o.startswith(("Kismet", "Blueprint")))

    api = [n for n in calls if is_api(n)]
    need = collections.defaultdict(set)
    for n in api:
        for c in cards_using[n]:
            need[c].add(n)
    ncards = sum(1 for c in d["classes"].values() if c["funcs"])
    order = sorted(api, key=lambda n: -len(cards_using[n]))
    print("\n游戏接口 %d 个；按使用卡数排序，实现前 N 个后“用到的接口全部实现”的卡：" % len(api))
    for n in (10, 20, 40, 60, 80, 100, 150, 200, len(order)):
        top = set(order[:n])
        covered = ncards - sum(1 for c in need if not need[c] <= top)
        print("  前 %4d 个 → %4d / %d 张" % (n, covered, ncards))

    if not funcs_dir:
        return
    where = collections.defaultdict(list)            # 函数名 → [(类, 字节码长度)]
    for fp in glob.glob(os.path.join(funcs_dir, "funcs_*.txt")):
        cn = os.path.basename(fp)[6:-4]
        for ln in open(fp, encoding="utf-8-sig", errors="replace"):
            m = re.match(r"Function (\S+) script@\+\d+ len=(\d+)", ln.strip())
            if m:
                where[m.group(1)].append((cn, int(m.group(2))))
    kinds = collections.Counter()
    kind_cards = collections.Counter()
    for n in api:
        w = where.get(n, [])
        if any(ln > 0 for _, ln in w):
            k = "蓝图：" + "/".join(sorted({c for c, ln in w if ln > 0}))
        elif w:
            k = "原生：" + "/".join(sorted({c for c, _ in w}))
        else:
            k = "没找到"
        kinds[k] += 1
        kind_cards[k] += len(cards_using[n])
    print("\n游戏接口的实现方式（接口数 / 使用它们的卡数之和）：")
    for k, v in kinds.most_common():
        print("  %-60s %4d  %6d" % (k, v, kind_cards[k]))


if __name__ == "__main__":
    main()
