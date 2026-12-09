"""用游戏蓝图字节码生成 data/generators.json 的候选（开发 / 随机 / 三选一的候选池、卡面指定的牌）。

一次性数据提取（结果提交在 data/ 里，构建时不需要本脚本）：
  1. 游戏运行中（菜单即可）导出卡牌类数据：
       app_cpp\\bin\\KardsTip.exe --dump-card-data app_cpp\\live\\card_data.json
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

# 卡面效果写明生成进己方手牌 / 牌库（“加入敌方手牌 / 卡组”是给对手的，另记 enemy，见 ENEMY_TEXT）
GEN_TEXT = re.compile(r"开发|洗入(?!敌方)|加入(?!敌方)[^。；]*?(手牌|手中|卡组)")
ENEMY_TEXT = re.compile(r"(洗入|加入)敌方(手牌|手中|卡组)")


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


TYPE_ZH = {1: "", 2: "指令", 3: "坦克", 4: "战斗机", 5: "轰炸机", 6: "步兵", 7: "火炮", 11: "反制"}
NATION_ZH = {1: "德国", 2: "英国", 3: "日本", 4: "苏联", 5: "美国", 6: "法国", 7: "意大利", 8: "波兰", 9: "芬兰", 10: "澳新", 12: "中立"}
RARITY_ZH = {1: "标准", 2: "限定", 3: "特殊", 4: "精英"}


def sync_new_cards(cards, dpath, tpath, apath):
    """把游戏新版本里新增、但 card_details.json / cards.json 还没有的卡直接从 --dump-card-data 补入
    （只补缺失项，不覆盖已有中文条目；支持可获得卡组与 OnlySpawnable=3）。"""
    details = json.load(open(dpath, encoding="utf-8"))
    titles = json.load(open(tpath, encoding="utf-8"))
    aliases = json.load(open(apath, encoding="utf-8")) if os.path.isfile(apath) else {}
    added_det, added_tit = [], []
    valid_sets = kp.ATTAINABLE_SETS | {3}
    for c in cards:
        cid = c.get("name", "")
        if not cid or cid in aliases or c.get("cipher"):
            continue
        if c.get("set") not in valid_sets or c.get("type") not in TYPE_ZH:
            continue
        title = (c.get("title") or "").strip()
        if not title:
            continue
        if cid not in details:
            t = c["type"]
            is_unit = t in (3, 4, 5, 6, 7)
            is_hq = (t == 1)
            details[cid] = {
                "atk": c["attack"] if is_unit else -1,
                "cost": -1 if is_hq else c["kredits"],
                "def": c["defense"] if is_unit else -1,
                "nation": "" if is_hq else NATION_ZH.get(c.get("faction"), ""),
                "op": c["op"] if is_unit else -1,
                "rarity": "" if is_hq else RARITY_ZH.get(c.get("rarity"), ""),
                "text": (c.get("text") or "").strip(),
                "title": title,
                "type": TYPE_ZH[t],
            }
            added_det.append(cid)
        if cid not in titles:
            titles[cid] = title
            added_tit.append(cid)
    if added_det:
        json.dump(details, open(dpath, "w", encoding="utf-8"), ensure_ascii=False, indent=0, sort_keys=True)
    if added_tit:
        json.dump(titles, open(tpath, "w", encoding="utf-8"), ensure_ascii=False, indent=1, sort_keys=True)
    return added_det, added_tit


def sync_stats(cards, path):
    """用游戏类默认对象的数值校正 card_details.json（底稿来自网站卡牌库 cards.db，可能落后于游戏的平衡更新，
    如第 2 西非旅 1 费 1/2 → 2 费 1/3）。只改费用 / 攻防 / 行动费用，卡面文字仍是底稿的。
    cipher ≠ 0 的类默认对象数值是加密的，跳过；底稿里攻防 / 行动费用为 -1（指令等）的保持 -1。
    → 返回改动列表 [(卡名, 字段, 旧值, 新值)]"""
    details = json.load(open(path, encoding="utf-8"))
    changed = []
    for c in cards:
        d = details.get(c["name"])
        if not d or c.get("cipher"):
            continue
        for field, key in (("cost", "kredits"), ("atk", "attack"), ("def", "defense"), ("op", "op")):
            new = c.get(key)
            if new is None or new < 0 or d.get(field, -1) < 0 or d[field] == new:
                continue
            changed.append((c["name"], field, d[field], new))
            d[field] = new
    if changed:
        json.dump(details, open(path, "w", encoding="utf-8"), ensure_ascii=False, indent=0, sort_keys=True)
    return changed


def converters(classes, details):
    """转换（ConvertCard）：字节码调用 ConvertCard 的卡 → {"into": [卡名常量], "zone": "hand"|"deck"|"board"}。
    转换后的牌是新实例（新 id，ConvertCard 返回 NewCardIDs），来源是执行转换的这张卡，不是被转换的原卡。
    into：同一函数里引用的卡名常量（卡面指定的结果）；空 = 结果取决于对局（如“转换为 1 个单位”）。
    zone：新牌落在哪（卡面文字：提到手牌 → hand，卡组 → deck，否则在战场）；记牌器按它配对“原卡离开 + 新 id 出现”。
    self：转换的是这张卡自己（蚊式回合结束时互相转换、第 123 步兵团等）。
    on_play：打出（反制：触发）时就转换；false = 场上触发型（四号坦克歼击车）。"""
    out = {}
    for cn, cls in classes.items():
        name = cls.get("card", {}).get("name") or cn[:-2]
        into, hit = set(), False
        for f in cls["funcs"].values():
            ns = f.get("names", {}).values()
            if any(n == "ConvertCard" for n in ns):
                hit = True
                into |= {n for n in ns if n.startswith("card_")}
        if not hit:
            continue
        eff = (details.get(name, {}).get("text") or "").split("\n\n")[0]
        zone = None
        for sent in [s for s in re.split(r"(?<=[。；])", eff) if "转换" in s] + [eff]:   # 先看“转换”那一句
            if "手牌" in sent or "手中" in sent:
                zone = "hand"
            elif "卡组" in sent:
                zone = "deck"
            if zone:
                break
        zone = zone or "board"
        # 自我转换：“将本单位转换为…”，或没有宾语的“…时，转换为…”（蚊式、远距离交战）
        sents = [s for s in re.split(r"(?<=[。；])", eff) if "转换" in s]
        self_conv = any("本单位转换" in s or (re.search(r"(^|[，。；])转换为", s) and "将其" not in s) for s in sents)
        # 打出时就转换：指令 / 反制（反制在触发时才公开），或单位的“部署：”效果；其余单位是场上触发的（四号坦克歼击车）
        typ = details.get(name, {}).get("type", "")
        on_play = typ in ("指令", "反制") or eff.lstrip().startswith("部署：")
        out[name] = {"into": sorted(into), "zone": zone, "self": self_conv, "on_play": on_play}
    return out


def main():
    dump = sys.argv[1] if len(sys.argv) > 1 else os.path.join(APP, "live", "card_data.json")
    gpath = os.path.join(APP, "data", "generators.json")
    gens = json.load(open(gpath, encoding="utf-8"))
    classes, sym, cards = load_dump(dump)
    dpath = os.path.join(APP, "data", "card_details.json")
    tpath = os.path.join(APP, "data", "cards.json")
    apath = os.path.join(APP, "data", "card_aliases.json")
    added_det, added_tit = sync_new_cards(cards, dpath, tpath, apath)
    if added_det or added_tit:
        print("new cards synced from game data: +%d details, +%d titles" % (len(added_det), len(added_tit)))
    synced = sync_stats(cards, dpath)
    print("card_details: %d stat fields synced from game data%s" % (
        len(synced), "".join("\n  %s %s %d -> %d" % x for x in synced)))
    details = json.load(open(dpath, encoding="utf-8"))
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
        # 只生成进对手手牌 / 卡组（字节码 SpawnCardIn*BySide 的归属方参数是 GetOppositeSide，卡面写“敌方”）：
        # 卡名是卡面指定的常量，双方都看得到是哪张
        enemy = r["enemy_hand"] | r["enemy_deck"]
        if not to_hidden and not g and enemy and ENEMY_TEXT.search(eff):
            where = "deck" if r["enemy_deck"] and not r["enemy_hand"] else "hand"
            out[cid] = {"where": where, "count": 0 if r["count_dyn"] else gen_count(text), "shown": True, "kind": "fixed",
                        "cands": sort_cands(enemy, details), "label": effect_clause(text) or eff, "enemy": True}
            stats["fixed"] += 1
            stats["new"] += 1
            continue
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
        if r["count_dyn"]:
            g["count"] = 0                             # 张数取决于对局（字节码里张数参数不是常量）
        if old != (kind, sorted(cands)):
            stats["changed"].append(cid)
        stats[kind] += 1
        out[cid] = with_stages(g, r, text, details)

    json.dump(out, open(gpath, "w", encoding="utf-8"), ensure_ascii=False, indent=1, sort_keys=True)
    conv = converters(classes, details)
    json.dump(conv, open(os.path.join(APP, "data", "converters.json"), "w", encoding="utf-8"),
              ensure_ascii=False, indent=1, sort_keys=True)
    print("converters: %d" % len(conv))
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
