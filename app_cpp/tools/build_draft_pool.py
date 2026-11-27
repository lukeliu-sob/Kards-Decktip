"""竞技场卡池：assets/arena_pool.json（按中文卡名维护的名单）→ data/draft_pool.json（按游戏内部卡名）。

卡池更新时运行，结果入库；构建时 gen_data_inc.py 把 draft_pool.json 编进 card_details.inc 的 kDraftPool。

  python app_cpp/tools/build_draft_pool.py [--game app_cpp/live/card_data.json] [--from-game app_cpp/live/draft_pool_game.json]

需要 --dump-card-data 的导出（默认 live/card_data.json，与 extract_generators.py 相同）。
--from-game：先用 KardsTip.exe --dump-draft-pool 的导出（收藏界面只勾“竞技场卡池”时游戏筛选出的内部名）重写
arena_pool.json：每张带 id；稀有度取游戏；国家沿用原 arena_pool.json（波兰双国家卡等），新进卡池的卡只有游戏里的
单一国家，列出来供手工补。再照常转换。卡池以开发端为准，发新版前运行一次（MAINTENANCE.md 第 7 节）。
条目带 id 时直接按 id；否则卡名 → 内部名：按 data/card_details.json 的 title 与 data/cards.json 的卡名反查，data/card_aliases.json 把数据里的
旧 id 换成游戏现在的内部名；只留游戏里存在、且在可获得卡组（kismet_pools.ATTAINABLE_SETS）里的卡牌类。
同名仍有多张时按游戏里的国家 / 稀有度筛。有卡名对不上 / 有歧义 / 稀有度国家与游戏不符时报错退出，不写文件。
核对游戏里的实际卡池用 KardsTip.exe --diag-draft-pool。

--from-config：不进收藏界面，按服务器下发的数据推出卡池，再照 --from-game 重写 arena_pool.json。来源是
--dump-sim-data 的导出或一份对局记录（取 header），需要其中的 server_config 与 session：
  可获得卡组的卡（kismet_pools.ATTAINABLE_SETS）− 总部 − 此刻被轮换收起的卡 − draft_card_limits.blacklist + draft_card_limits.whitelist
“此刻”：对局记录取 header.start_unix_ms，--dump-sim-data 的导出取文件修改时间。2026-11-27 与 --dump-draft-pool 逐张一致（936 张）。
--check：只对比推出的卡池与现在的 draft_pool.json，不写文件（不同时退出码 1）。
"""

import argparse
import datetime
import json
import os
import re
import sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kismet_pools import ATTAINABLE_SETS  # noqa: E402

APP = os.path.normpath(os.path.join(HERE, ".."))
SRC = os.path.join(APP, "assets", "arena_pool.json")
DST = os.path.join(APP, "data", "draft_pool.json")
DETAILS = os.path.join(APP, "data", "card_details.json")
TITLES = os.path.join(APP, "data", "cards.json")
ALIASES = os.path.join(APP, "data", "card_aliases.json")
GAME = os.path.join(APP, "live", "card_data.json")

NATIONS = ["germany", "britain", "japan", "soviet", "usa", "france", "italy", "poland", "finland", "anzac"]  # EFactionEnum 1..10
RARITIES = ["Standard", "Limited", "Special", "Elite"]                                                     # rarity 1..4
TYPE_LOCATION = 1                  # ECardType：总部
UNIX_EPOCH_TICKS = 621355968000000000   # FDateTime 1970-01-01（0001-01-01 起的 100ns 数）


def norm(s):
    return re.sub(r"\s+", "", s or "")


def load(p):
    with open(p, encoding="utf-8") as f:
        return json.load(f)


def title_of(cid, details, titles, aliases):
    """内部名 → 中文卡名（同 main.cpp zh_of：现名沿用 card_aliases.json 里旧 id 的详情）。"""
    for k in (cid, aliases.get(cid)):
        if k and details.get(k, {}).get("title"):
            return details[k]["title"]
    for k in (cid, aliases.get(cid)):
        z = titles.get(k) if k else None
        if z and len(z.encode()) > 2 and not z.startswith("card_") and "_" not in z:
            return z
    return cid


def load_server_data(path):
    """--dump-sim-data 的导出或对局记录 → (server_config, session, 服务器时间 unix_ms, 说明)；缺数据时 config 为 None。"""
    if path.lower().endswith(".jsonl"):
        with open(path, encoding="utf-8") as f:
            for line in f:
                h = json.loads(line)
                if h.get("type") == "header":
                    return h.get("server_config"), h.get("session") or {}, int(h.get("start_unix_ms") or 0), "对局记录 header"
        return None, {}, 0, "对局记录（没有 header）"
    d = load(path)
    return d.get("server_config"), d.get("session") or {}, int(os.path.getmtime(path) * 1000), "--dump-sim-data 导出"


def pool_from_config(game, cfg, session, unix_ms):
    """按服务器数据推出竞技场卡池（内部名集合）。卡池轮换同模拟器 World.set_session / 游戏 IsCardReserved：
    按生效时间顺序，取服务器时间之前最后一次含这张卡的轮换（to_be_reserved 收起 / coming_back 放回），没有时看卡面 reserved。"""
    lim = cfg.get("draft_card_limits") or {}
    black, white = set(lim.get("blacklist") or ()), set(lim.get("whitelist") or ())
    now = UNIX_EPOCH_TICKS + unix_ms * 10_000
    reserved = {}
    changes = sorted(session.get("cards_reserve_changes") or (), key=lambda c: (c.get("activation_date") or {}).get("Ticks", 0))
    for c in changes:
        if (c.get("activation_date") or {}).get("Ticks", 0) > now:
            continue
        for i in c.get("to_be_reserved") or ():
            reserved[i] = True
        for i in c.get("coming_back") or ():
            reserved[i] = False
    pool = set()
    for i, g in game.items():
        if i in white:
            pool.add(i)
        elif (g["set"] in ATTAINABLE_SETS and g["type"] != TYPE_LOCATION and i not in black
              and not reserved.get(i, bool(g.get("reserved")))):
            pool.add(i)
    return pool, len(black), len(white)


def from_config(path, game, check):
    """--from-config：返回 (内部名列表, source, filters)；--check 时只打印差异。出错返回 None。"""
    cfg, session, unix_ms, kind = load_server_data(path)
    if not isinstance(cfg, dict) or "draft_card_limits" not in cfg:
        print(f"{path}（{kind}）里没有 server_config.draft_card_limits：用 V2.25 起的 --dump-sim-data 导出或对局记录")
        return None
    pool, nb, nw = pool_from_config(game, cfg, session, unix_ms)
    when = datetime.datetime.fromtimestamp(unix_ms / 1000).strftime("%Y-%m-%d %H:%M")
    print(f"按服务器配置推出 {len(pool)} 张（{kind}，{when}；黑名单 {nb}、白名单 {nw}）")
    if check:
        cur = set(load(DST).get("cards", {})) if os.path.isfile(DST) else set()
        add, rem = sorted(pool - cur), sorted(cur - pool)
        print(f"与 draft_pool.json（{len(cur)} 张）对比：多 {len(add)}，少 {len(rem)}")
        for i in add:
            print("  + " + i)
        for i in rem:
            print("  - " + i)
        return sorted(pool), bool(add or rem)
    return sorted(pool), f"build_draft_pool.py --from-config（{kind}，{when}）", "server_config.draft_card_limits"


def from_game(dump, game, details, titles, aliases, derived=None):
    """用 --dump-draft-pool 的导出（或 --from-config 推出的 (ids, source, filters)）重写 arena_pool.json。
    返回 0 成功 / 1 出错（不写文件）。"""
    if derived:
        ids, source, filters = derived
        d = {"source": source, "filters": filters}
    else:
        d = load(dump)
        ids = sorted(set(d.get("cards", [])))
        print(f"游戏导出 {len(ids)} 张（{d.get('source', '?')}）")
        print(f"filters: {d.get('filters', '')}")
    bad = [i for i in ids if i not in game]
    if bad:
        print(f"{len(bad)} 张不在 card_data.json 里（先重新 --dump-card-data），未写入 {SRC}：")
        for i in bad:
            print("  " + i)
        return 1
    old_nat = {}   # 原 arena_pool.json 已有的国家（按内部名）
    if os.path.isfile(DST):
        old_nat = {k: v["nations"] for k, v in load(DST).get("cards", {}).items()}
    prev = load(SRC) if os.path.isfile(SRC) else {"cards": []}
    for c in prev.get("cards", []):
        if c.get("id"):
            old_nat[c["id"]] = c["nations"]
    cards, new = [], []
    for i in ids:
        g = game[i]
        fac = NATIONS[g["faction"] - 1] if 1 <= g["faction"] <= len(NATIONS) else None
        if fac is None or not 1 <= g["rarity"] <= len(RARITIES):
            print(f"{i}: 游戏里的国家 / 稀有度无法识别（{g['faction']} {g['rarity']}），未写入 {SRC}")
            return 1
        nations = old_nat.get(i)
        if not nations or fac not in nations:
            nations = [fac]
            new.append(i)
        cards.append({"id": i, "name": title_of(i, details, titles, aliases),
                      "rarity": RARITIES[g["rarity"] - 1], "nations": nations})
    old_ids = set(old_nat)
    removed = sorted(old_ids - set(ids))
    meta = {"total": len(cards), "source": d.get("source", ""), "filters": d.get("filters", "")}
    with open(SRC, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"meta": meta, "cards": cards}, f, ensure_ascii=False, indent=1)
        f.write("\n")
    print(f"arena pool: {len(cards)} 张 -> {SRC}（新进 {len(new)}，移出 {len(removed)}）")
    for i in new:
        print(f"  + {i} {title_of(i, details, titles, aliases)}  国家只有游戏里的 {NATIONS[game[i]['faction'] - 1]}，双国家卡手工补 nations")
    for i in removed:
        print(f"  - {i} {title_of(i, details, titles, aliases)}")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--game", default=GAME, help="--dump-card-data 的导出（默认 live/card_data.json）")
    ap.add_argument("--from-game", metavar="DUMP", help="KardsTip.exe --dump-draft-pool 的导出：先据此重写 arena_pool.json")
    ap.add_argument("--from-config", metavar="SRC", help="--dump-sim-data 的导出或对局记录：按服务器配置推出卡池，先据此重写 arena_pool.json")
    ap.add_argument("--check", action="store_true", help="配合 --from-config：只对比 draft_pool.json，不写文件")
    args = ap.parse_args()
    if args.from_game and args.from_config:
        ap.error("--from-game 与 --from-config 只能选一个")
    if args.check and not args.from_config:
        ap.error("--check 要配合 --from-config")
    sys.stdout.reconfigure(encoding="utf-8")
    if not os.path.isfile(args.game):
        print(f"找不到 {args.game}：先在游戏运行时执行 KardsTip.exe --dump-card-data {GAME}")
        return 1

    details, titles, aliases = load(DETAILS), load(TITLES), load(ALIASES)
    game = {v["card"]["name"]: v["card"] for v in load(args.game)["classes"].values() if "card" in v}
    if args.from_config:
        r = from_config(args.from_config, game, args.check)
        if r is None:
            return 1
        if args.check:
            return 1 if r[1] else 0
        if from_game(None, game, details, titles, aliases, derived=r):
            return 1
    elif args.from_game and from_game(args.from_game, game, details, titles, aliases):
        return 1
    src = load(SRC)
    old2new = {old: new for new, old in aliases.items()}

    # 中文卡名 → 内部名候选（只留游戏里存在、可获得的卡牌类）
    by_title = defaultdict(set)
    for k, d in details.items():
        by_title[norm(d.get("title"))].add(old2new.get(k, k))
    for k, z in titles.items():
        if len(z.encode()) > 2 and not z.startswith("card_") and "_" not in z:   # 旧卡名表的垃圾值（同 main.cpp zh_of）
            by_title[norm(z)].add(old2new.get(k, k))

    out, errors = {}, []
    for c in src["cards"]:
        name, rarity, nations = c["name"], c["rarity"], c["nations"]
        if rarity not in RARITIES or not nations or any(n not in NATIONS for n in nations):
            errors.append(f"{name}: 稀有度 / 国家无法识别（{rarity} {nations}）")
            continue
        r = RARITIES.index(rarity) + 1
        facs = {NATIONS.index(n) + 1 for n in nations}
        if c.get("id"):    # --from-game 写出的条目直接按 id
            i = c["id"]
            if i not in game or game[i]["set"] not in ATTAINABLE_SETS:
                errors.append(f"{name}（{i}）: {'游戏里没有这个卡牌类' if i not in game else '卡组 %s 不在 kismet_pools.ATTAINABLE_SETS 里' % game[i]['set']}")
                continue
            ids = [i]
        else:
            ids = sorted(i for i in by_title.get(norm(name), ()) if i in game and game[i]["set"] in ATTAINABLE_SETS)
        if len(ids) > 1:   # 同名：按游戏里的国家 / 稀有度筛
            ids = [i for i in ids if game[i]["rarity"] == r and game[i]["faction"] in facs] or ids
        if len(ids) != 1:
            errors.append(f"{name}: {'找不到对应的内部名' if not ids else '有歧义 ' + ', '.join(ids)}")
            continue
        cid = ids[0]
        if cid in out:
            errors.append(f"{name}: 与另一张卡名对到同一个内部名 {cid}")
            continue
        g = game[cid]
        if g["rarity"] != r:
            errors.append(f"{name}（{cid}）: 稀有度 {rarity} 与游戏（{g['rarity']}）不符")
        if g["faction"] not in facs:
            errors.append(f"{name}（{cid}）: 国家 {nations} 不含游戏里的国家（{g['faction']}）")
        out[cid] = {"rarity": rarity, "nations": nations}

    if errors:
        print(f"{len(errors)} 个问题，未写入 {DST}：")
        for e in errors:
            print("  " + e)
        return 1
    with open(DST, "w", encoding="utf-8", newline="\n") as f:
        json.dump({"meta": src.get("meta", {}), "cards": {k: out[k] for k in sorted(out)}}, f, ensure_ascii=False, indent=1)
        f.write("\n")
    print(f"draft pool: {len(out)} cards -> {DST}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
