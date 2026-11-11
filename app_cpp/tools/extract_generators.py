"""用游戏蓝图字节码生成 data/generators.json 的候选（开发 / 随机 / 三选一的候选池、卡面指定的牌）。

一次性数据提取（结果提交在 data/ 里，构建时不需要本脚本）：
  1. 游戏运行中（菜单即可）导出卡牌类数据：
       app_cpp\\bin\\KardsReplica.exe --dump-card-data app_cpp\\live\\card_data.json
  2. python app_cpp/tools/extract_card_details.py        （卡面文本 → card_details.json + generators.json 底稿）
  3. python app_cpp/tools/extract_generators.py [card_data.json]   （本脚本：用字节码改写 generators.json）
  4. python app_cpp/gen_data_inc.py

底稿里的 where / count / shown 来自卡面文本，保留；本脚本改写 kind / cands / label，并补上底稿没有、
但卡面写明进手牌 / 牌库、字节码也确有生成的牌：
  · 候选池（kind=pool）：遍历 GetAllActiveStaticCards 的循环里能被加入数组的静态卡（kismet_pools.PoolFinder）。
    条件取决于对局（来源方主国、JSON 字段）时取上界，记 dynamic=true，label 注明。
  · 卡名常量（kind=fixed）：流到 SpawnCardInHandBySide / SpawnCardInDeckBySide 卡名参数的 FName 常量，
    以及 GetChooseSpawnCards 里 GetStaticCard 指名的牌。
  · 只放到战场的生成（SpawnCardOnBattlefield 等）不收录：战场是公开区，记牌器不需要提示。
  · 卡牌类没有任何函数的老兵卡（*_vet）沿用本体的结果（运行时老兵用本体逻辑）。
  · 预报（kind=forecast）与只能给规则说明的（note，且字节码也给不出候选的）保持底稿。
"""

import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, HERE)

import kismet                     # noqa: E402
import kismet_pools as kp         # noqa: E402
from extract_card_details import gen_count, gen_shown   # noqa: E402

# 卡面效果写明生成进己方手牌 / 牌库（“加入敌方手牌 / 卡组”是给对手的，不算）
GEN_TEXT = re.compile(r"开发|洗入(?!敌方)|加入(?!敌方)[^。；]*?(手牌|手中|卡组)")


def load_dump(path):
    d = json.load(open(path, encoding="utf-8"))
    sym = {int(k, 16): v for k, v in d["sym"].items()}
    cards = [kp.Card(v["card"]) for v in d["classes"].values() if "card" in v]
    return d["classes"], sym, cards


def analyze(cls, sym, cards, by_name):
    """一个卡牌类 → {"pool": [Card], "dynamic", "hand", "deck", "choose", "dyn_hand", "dyn_deck", "board",
                     "develop"（有 GetChooseSpawnCards）, "fails"}"""
    funcs, fails = {}, []
    for fn, f in cls["funcs"].items():
        try:
            funcs[fn] = kismet.decode(f["hex"], {int(k): v for k, v in f["names"].items()}, sym)
        except (kismet.KismetError, IndexError, ValueError) as e:
            fails.append("%s: %s" % (fn, e))
    src = cls.get("card", {})
    src_res = src.get("reserved") == 1

    def run(force):
        pool, dynamic = [], False
        for st in funcs.values():
            res, unk = kp.PoolFinder(st, cards, by_name, src_res, force).pools()
            if res:
                dynamic |= unk
            for lst in res.values():
                for c in lst:
                    if c not in pool:
                        pool.append(c)
        return pool, dynamic

    pool, dynamic = run(False)
    # 预备模式：服务器会给 reserved 的牌（不管来源卡是否 reserved）。来源卡本身 reserved 时两者相同
    rpool = pool if src_res else run(True)[0]
    info = kp.spawn_info(funcs)
    rnd = any(s[0] in ("expr", "let") and "Random" in kismet.fmt(s) for st in funcs.values() for _, s in st)
    info.update(pool=pool, rpool=rpool, dynamic=dynamic, develop="GetChooseSpawnCards" in funcs, fails=fails,
                nfuncs=len(cls["funcs"]), random=rnd)
    info["stages"] = develop_stages(funcs.get("GetChooseSpawnCards"), cards, by_name, src_res)
    return info


def develop_stages(st, cards, by_name, src_res):
    """多段开发（先开发一张、再开发一张）：GetChooseSpawnCards 开头读 JSON 'oneChosen'，
    未找到（第 1 段）跳到后半部分，找到（第 2 段）走前半部分。按语句偏移把候选池循环 / 指名的牌分到两段。
    → [{"pool": [Card], "rpool": [Card], "named": set}, …]（按段顺序）；不是多段开发时返回 []"""
    if not st:
        return []
    split = None
    for i, (_, s) in enumerate(st[:4]):
        if s[0] == "jifnot" and "JSON_GetBool_found" in kismet.fmt(s[1]) and i > 0 \
                and "'oneChosen'" in kismet.fmt(st[i - 1][1]):
            split = s[2]
            break
    if split is None:
        return []
    stages = [{"pool": [], "rpool": [], "named": set()} for _ in range(2)]
    seg = lambda off: 0 if off >= split else 1
    for force, key in ((False, "pool"), (True, "rpool")):
        pf = kp.PoolFinder(st, cards, by_name, src_res, force)
        for start, inc, arr in pf.loops():
            dst = stages[seg(st[start][0])][key]
            for card in arr:
                if pf.run_body(start, inc, card)[0] and card not in dst:
                    dst.append(card)
    for off, s in st:
        e = s[2] if s[0] == "let" else s[1] if s[0] == "expr" else None
        if e and e[0] == "call" and e[1] == "GetStaticCard" and e[3] and e[3][0][0] == "name":
            stages[seg(off)]["named"].add(e[3][0][1])
    return stages


def stage_labels(text, n):
    """卡面效果按“开发”拆成 n 句：不含“开发”的分句（条件）并到后一句。拆不出 n 句时返回 None"""
    eff = (text or "").split("\n\n")[0]
    parts, cur = [], ""
    for c in re.split(r"(?<=[，。；])", eff):
        cur += c
        if "开发" in c:
            parts.append(cur.strip().rstrip("，。；"))
            cur = ""
    if cur.strip() and parts:
        parts[-1] += cur.strip().rstrip("，。；")
    # 双方都可能打出：卡组归属以出牌方为主语
    parts = [re.sub(r"^然后", "", p).replace("敌方卡组", "出牌方对手卡组").replace("友方卡组", "出牌方卡组") for p in parts]
    return parts if len(parts) == n else None


def effect_clause(text):
    """卡面第一段里描述生成的那一句"""
    eff = (text or "").split("\n\n")[0].replace("加入手中", "加入手牌")
    for sent in re.split(r"(?<=[。；])", eff):
        if GEN_TEXT.search(sent) or "随机" in sent:
            return sent.strip()
    return eff.strip()


def sort_cands(names, details):
    """按费用、卡名排序；同名卡（变体 / 老兵）只留一张"""
    def key(n):
        d = details.get(n, {})
        return (d.get("cost", 99) if d.get("cost", -1) >= 0 else 99, d.get("title") or n, n)
    seen, out = set(), []
    for n in sorted(names, key=key):
        t = details.get(n, {}).get("title") or n
        if t in seen:
            continue
        seen.add(t)
        out.append(n)
    return out


def with_stages(g, r, text, details):
    """多段开发：记各段的说明与候选（stages），界面可分段查看；合并的 cands 仍用于归因。张数至少为段数"""
    g.pop("stages", None)
    st = r.get("stages") or []
    labels = stage_labels(text, len(st)) if st else None
    if not st or not labels:
        return g
    out = []
    for lab, sg in zip(labels, st):
        named = sort_cands(sg["named"], details)
        titles = {details.get(c, {}).get("title") or c for c in named}
        pool = {c["name"] for c in sg["pool"]}
        cands = named + [c for c in sort_cands(pool - sg["named"], details)
                         if (details.get(c, {}).get("title") or c) not in titles]
        have = {details.get(c, {}).get("title") or c for c in cands}
        rpool = {c["name"] for c in sg["rpool"]} - pool - sg["named"]
        rcands = [c for c in sort_cands(rpool, details) if (details.get(c, {}).get("title") or c) not in have]
        e = {"label": lab, "cands": cands}
        if rcands:
            e["rcands"] = rcands
        out.append(e)
    g["stages"] = out
    g["count"] = max(g.get("count", 1), len(out))
    return g


def main():
    dump = sys.argv[1] if len(sys.argv) > 1 else os.path.join(APP, "live", "card_data.json")
    gpath = os.path.join(APP, "data", "generators.json")
    gens = json.load(open(gpath, encoding="utf-8"))
    details = json.load(open(os.path.join(APP, "data", "card_details.json"), encoding="utf-8"))
    classes, sym, cards = load_dump(dump)
    by_name = {c["name"]: c for c in cards}
    # 卡池里的牌用游戏内部名；card_details 里没有的（新卡）用 CDO 的费用排序
    for c in cards:
        details.setdefault(c["name"], {"title": "", "cost": c["kredits"]})

    res = {}
    for cn, cls in classes.items():
        name = cls.get("card", {}).get("name") or cn[:-2]
        res[name] = analyze(cls, sym, cards, by_name)
    for name, r in res.items():                       # 老兵卡沿用本体
        if r["nfuncs"] == 0 and name.endswith("_vet") and name[:-4] in res:
            base = dict(res[name[:-4]]); base["inherited"] = name[:-4]
            res[name] = base

    stats = {"pool": 0, "fixed": 0, "new": 0, "kept": 0, "changed": []}
    out = {}
    for cid in sorted(set(gens) | set(res)):
        g = dict(gens.get(cid, {}))
        r = res.get(cid)
        text = details.get(cid, {}).get("text", "")
        if not r or (g and g.get("kind") == "forecast"):
            if g:
                out[cid] = g; stats["kept"] += 1
            continue
        literal = r["hand"] | r["deck"] | r["choose"]
        to_hidden = r["develop"] or r["hand"] or r["deck"] or r["dyn_hand"] or r["dyn_deck"]
        eff = (text or "").split("\n\n")[0]
        if not g and not (to_hidden and GEN_TEXT.search(eff)):
            continue                                   # 只放战场 / 卡面没写进手牌牌库：不收录
        to_pool = r["develop"] or r["dyn_hand"] or r["dyn_deck"]
        pool = [c["name"] for c in r["pool"]] if to_pool else []
        rpool = [c["name"] for c in r["rpool"]] if to_pool else []
        # 指名的牌在前（卡面指定，玩家能确定），候选池在后
        if g.get("kind") == "fixed":
            literal |= set(g.get("cands", []))         # 卡面引号里的牌（有些走字节码追不到的生成接口）
        named = sort_cands(literal, details)
        if pool:
            kind = "pool"
            titles = {details.get(c, {}).get("title") or c for c in named}
            cands = named + [c for c in sort_cands(set(pool) - literal, details)
                             if (details.get(c, {}).get("title") or c) not in titles]
            # 预备模式才有的候选（reserved 的牌）：记牌器判定为预备模式时并入
            have = {details.get(c, {}).get("title") or c for c in cands}
            rcands = [c for c in sort_cands(set(rpool) - set(pool) - literal, details)
                      if (details.get(c, {}).get("title") or c) not in have]
            if len(cands) == 1 and not r["dynamic"]:
                kind = "fixed"                         # 规则只允许 1 张：玩家能确定是哪张（预备模式下按并入后的张数）
        elif literal:
            # 只有指名的牌：底稿已分类的沿用；新收录的有随机调用且多于 1 张算随机池
            kind = g["kind"] if g.get("kind") in ("pool", "fixed") else \
                "pool" if r["random"] and len(named) > 1 else "fixed"
            cands, rcands = named, []
        else:
            if g:
                out[cid] = with_stages(g, r, text, details); stats["kept"] += 1
            continue
        if not g:
            where = "deck" if (r["deck"] or r["dyn_deck"]) and not (r["hand"] or r["dyn_hand"] or r["develop"]) else "hand"
            g = {"where": where, "count": gen_count(text), "shown": gen_shown(where, text)}
            stats["new"] += 1
        clause = effect_clause(text) or g.get("label", "")
        if kind == "pool" or rcands:
            # 张数由界面按当前模式实时给出，label 不写死
            label = clause + ("（候选按游戏规则列出，取决于对局，为上界）" if r["dynamic"] else "（候选按游戏规则列出）")
        else:
            label = g.get("label") or clause
        old = (g.get("kind"), sorted(g.get("cands", [])))
        g.update(kind=kind, cands=cands, label=label)
        if rcands:
            g["rcands"] = rcands
        else:
            g.pop("rcands", None)
        if r["dynamic"] and kind == "pool":
            g["dynamic"] = True
        else:
            g.pop("dynamic", None)
        if old != (kind, sorted(cands)):
            stats["changed"].append(cid)
        stats[kind] += 1
        out[cid] = with_stages(g, r, text, details)

    json.dump(out, open(gpath, "w", encoding="utf-8"), ensure_ascii=False, indent=1, sort_keys=True)
    # reserved 的卡（类默认对象 isReserved；含变体）：记牌器据此从我方卡组判断是否在预备模式
    reserved = sorted(c["name"] for c in cards if c["reserved"] == 1)
    json.dump(reserved, open(os.path.join(APP, "data", "reserved.json"), "w", encoding="utf-8"), indent=0)
    print("reserved cards: %d, sources with reserve-mode extras: %d" % (
        len(reserved), sum(1 for g in out.values() if g.get("rcands"))))
    fails = {k: v["fails"] for k, v in res.items() if v["fails"]}
    print("generators: %d (pool %d, fixed %d, kept %d, new %d, changed %d)" % (
        len(out), stats["pool"], stats["fixed"], stats["kept"], stats["new"], len(stats["changed"])))
    if fails:
        print("decode failures:", fails)
    return stats


if __name__ == "__main__":
    main()
