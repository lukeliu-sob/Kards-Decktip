"""Build data/card_details.json + data/generators.json from the kards-reverse workspace.

一次性数据提取（结果提交在 data/ 里，构建时不需要本脚本）：
  python tools/extract_card_details.py [kards-reverse 目录，默认 ../../kards-reverse]

输入：
  <kards-reverse>/cards.db: v5_tooltips(stem, zh, text_zh)  — 中文卡名 / 描述（原版助手的悬停表）
  assets/db/cards.db: cards(card_id, name_zh, description_zh…) — 项目卡牌库（网站 id），补全 / 纠正 / 收录新卡
  analysis/kards_site_full_cards.json                       — 费用 / 攻防 / 国家 / 类型 / 稀有度 / 是否在现行卡池
输出：
  data/card_details.json  {card_id: {title, text, type, nation, rarity, cost, op, atk, def}}
  data/generators.json    {card_id: {kind, where, label, cands: [card_id...]}}
    kind: fixed（卡面指定的牌）/ forecast（预报）/ pool（开发 / 随机，按规则推算的候选）/ note（只能给规则说明）
    where: hand / deck
"""

import json
import os
import re
import sqlite3
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.normpath(os.path.join(HERE, ".."))
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.normpath(os.path.join(APP, "..", "..", "kards-reverse"))

VARIANT = re.compile(r"_(bal|cam\d*|tut|test\d*|skirm|inv|new\d*|eg|brawl.*)$")
NATION_ZH = {"Germany": "德国", "Britain": "英国", "USA": "美国", "Soviet": "苏联", "Japan": "日本",
             "France": "法国", "Italy": "意大利", "Poland": "波兰", "Finland": "芬兰", "Anzac": "澳新",
             "Neutral": "中立"}
TYPE_ZH = {"infantry": "步兵", "tank": "坦克", "artillery": "火炮", "fighter": "战斗机", "bomber": "轰炸机",
           "order": "指令", "countermeasure": "反制"}
RARITY_ZH = {"Standard": "标准", "Limited": "限定", "Special": "特殊", "Elite": "精英"}
AIR = ("fighter", "bomber")
UNITS = ("infantry", "tank", "artillery", "fighter", "bomber")
ORDERS = ("order", "countermeasure")


def stem_of(cid: str) -> str:
    return re.sub(r"^card_[a-z]+_", "", cid)


def norm_key(s: str) -> str:
    """拼写归一：去重音、转小写、只留字母数字（运行时 C++ 端用同样规则）。"""
    import unicodedata
    return re.sub(r"[^a-z0-9]", "", unicodedata.normalize("NFKD", s).encode("ascii", "ignore").decode().lower())


def skel_key(s: str) -> str:
    """辅音骨架：再去掉元音。网站 id 会直接丢掉带重音的字母（régiment → rgiment），骨架两边一致。"""
    return re.sub(r"[aeiou]", "", norm_key(s))


def evidence(stem: str, name: str) -> int:
    """stem 里的编号（185th → 185）和单字母型号（me_bf_109_g → g）有几个出现在卡名里。"""
    name_l = name.lower()
    score = 0
    for tok in stem.split("_"):
        m = re.fullmatch(r"(\d+)(st|nd|rd|th|e|er)?", tok)
        if m and re.search(r"(?<!\d)" + m.group(1) + r"(?!\d)", name_l):
            score += 1
        elif re.fullmatch(r"[a-z]", tok) and re.search(r"(?<![a-z])" + tok + r"(?![a-z])", name_l):
            score += 1
    return score


def type_compatible(cid: str, typ: str) -> bool:
    """本地 id 前缀与卡牌类型是否一致：card_unit_ ↔ 单位，card_event_ ↔ 指令 / 反制；类型未知时不排除。"""
    if not typ:
        return True
    if cid.startswith("card_unit_"):
        return typ in UNITS
    if cid.startswith("card_event_"):
        return typ in ORDERS
    return True


PROJ_DB = os.path.join(APP, "assets", "db", "cards.db")   # 项目卡牌库（网站 id、中英文名与描述）
VARIANT_ANY = re.compile(r"_(bal\d*|cam\d*|tut|test\d*|skirm|inv|new\d*|eg|vet|brawl.*)$")


def merge_project_db(details, all_ids, imp, site, stats, tips):
    """用项目卡牌库 assets/db/cards.db 补全 / 纠正卡牌详情，并收录本地卡名表里没有的新卡。

    游戏内部名（card_<类型>_<stem>）与网站 id 不是同一套命名，依次尝试：
    import_id 关联 → stem 完全一致 → 去变体后缀 → 拼写归一唯一匹配 → 辅音骨架唯一匹配，且类型必须一致。
    只有 import_id 关联可靠到能改名（本地表有错名，如 Bf 109 G 被记成 Bf 109 E）；同 stem 不代表同一张牌
    （网站的 retribution 是“惩戒”，游戏的 card_event_retribution 是开发惩戒的“激怒”），其余匹配只补空缺。
    描述只补空缺（悬停表的描述带关键词解释，更完整）。库里匹配不到任何本地 id 的卡，按类型合成
    card_unit_ / card_event_ 前缀收录，供运行时遇到新卡时查名。
    """
    if not os.path.isfile(PROJ_DB):
        print("project cards.db not found, skip:", PROJ_DB)
        return
    con = sqlite3.connect("file:" + PROJ_DB + "?mode=ro", uri=True)
    rows = {}
    for cid, name_zh, desc_zh, ctype, nation in con.execute(
            "select card_id, name_zh, description_zh, card_type, nation from cards"):
        rows.setdefault(cid, (name_zh or "", (desc_zh or "").strip(), ctype or "", nation or ""))
    by_norm, by_skel, by_name = {}, {}, {}
    for k in rows:
        by_name.setdefault(rows[k][0], []).append(k)
        by_norm.setdefault(norm_key(k), []).append(k)
        by_skel.setdefault(skel_key(k), []).append(k)
    imp2card = {k: v["cardId"] for k, v in site.items()}

    def match(cid):
        st = stem_of(cid)
        base = VARIANT_ANY.sub("", st)
        ok = lambda k: k in rows and type_compatible(cid, rows[k][2])
        if imp.get(st) in imp2card and ok(imp2card[imp[st]]):
            return imp2card[imp[st]], True
        for k in (st, base):
            if ok(k):
                return k, False
        tip_name = tips.get(st, ("", ""))[0]
        for idx, key in ((by_norm, norm_key(base)), (by_skel, skel_key(base)), (by_name, tip_name)):
            hit = [k for k in idx.get(key, []) if ok(k)] if key else []
            if len(hit) == 1:
                return hit[0], False
        return None, False

    def blank(j):
        return {"title": "", "text": "",
                "type": TYPE_ZH.get(j.get("type", ""), ""), "nation": NATION_ZH.get(j.get("faction", ""), ""),
                "rarity": RARITY_ZH.get(j.get("rarity", ""), ""), "cost": j.get("kredits", -1) if j else -1,
                "op": j.get("operationCost", -1) if j and j.get("type") in UNITS else -1,
                "atk": j.get("attack", -1) if j and j.get("type") in UNITS else -1,
                "def": j.get("defense", -1) if j and j.get("type") in UNITS else -1}

    used, n_title, n_fix, n_text, n_new = set(), 0, 0, 0, 0
    for cid in all_ids:
        dbid, strong = match(cid)
        if not dbid:
            continue
        used.add(dbid)
        name_zh, desc_zh, _, _ = rows[dbid]
        d = details.get(cid)
        if d is None:
            d = details[cid] = blank(stats.get(dbid) or {})
        # 改名条件：import_id 关联（可靠），或 stem 里的编号 / 型号字母支持库里的名字而不支持本地名字
        # （悬停表有串行：第 186 雷电伞兵团 记在 185th_folgore 下，Bf 109 E 记在 me_bf_109_g 下）。
        # 名字错了，描述多半也属于另一张牌，一起换掉
        wrong = d["title"] and name_zh and d["title"] != name_zh and (
            strong or evidence(stem_of(cid), name_zh) > evidence(stem_of(cid), d["title"]))
        if name_zh and (not d["title"] or wrong):
            if d["title"]:
                n_fix += 1
                if desc_zh:
                    d["text"] = desc_zh
            else:
                n_title += 1
            d["title"] = name_zh
        if desc_zh and not d["text"]:
            d["text"] = desc_zh
            n_text += 1
        if d["cost"] < 0 and stats.get(dbid):
            for k2, v2 in blank(stats[dbid]).items():
                if k2 not in ("title", "text") and (d[k2] in ("", -1)):
                    d[k2] = v2
    for dbid, (name_zh, desc_zh, ctype, _) in rows.items():
        if dbid in used or not name_zh:
            continue
        cid = ("card_unit_" if ctype in UNITS else "card_event_") + dbid
        if cid in details:
            continue
        d = details[cid] = blank(stats.get(dbid) or {})
        d["title"], d["text"] = name_zh, desc_zh
        n_new += 1
    print(f"project cards.db: {len(rows)} rows, title filled {n_title}, title corrected {n_fix}, "
          f"description filled {n_text}, new cards {n_new}")


def main() -> None:
    titles = json.load(open(os.path.join(APP, "data", "cards.json"), encoding="utf-8"))
    ours = {}                                   # stem -> our card id
    for cid in sorted(titles):
        ours.setdefault(stem_of(cid), cid)
    # 本地 id 全集：卡名表 + 卡图文件名（卡名表比卡图旧，新卡只有卡图）
    all_ids = set(titles)
    art_dir = os.path.join(APP, "assets", "cards")
    if os.path.isdir(art_dir):
        for f in sorted(os.listdir(art_dir)):
            m = re.match(r"^(card_(?:unit|event|location)_.+)\.png$", f)
            if m:
                all_ids.add(m.group(1))
                ours.setdefault(stem_of(m.group(1)), m.group(1))
    all_ids = sorted(all_ids)
    db = sqlite3.connect(os.path.join(SRC, "cards.db"))
    tips, imp = {}, {}
    for s, i, zh, t in db.execute("select stem, import_id, zh, text_zh from v5_tooltips"):
        tips[s] = (zh or "", (t or "").strip())
        if i:
            imp[s] = i
    site = json.load(open(os.path.join(SRC, "analysis", "kards_site_full_cards.json"), encoding="utf-8"))
    by_imp = {k: v["json"] for k, v in site.items()}
    # 网站数据按 importId 索引；与 v5 悬停表的 import_id 关联到 stem，id 拼写不一致也能对上
    stats = {v["cardId"]: v["json"] for v in site.values()}
    for s, i in imp.items():
        if i in by_imp:
            stats[s] = by_imp[i]

    # 悬停表 / 网站数据都只按 stem 索引：同 stem 的单位与指令（如 card_event_sally 出动 / card_unit_sally Ki-21）
    # 会串号。逐个本地 id 处理，并要求类型一致（unit ↔ 单位类型，event ↔ 指令 / 反制）
    details = {}
    for cid in all_ids:
        st = stem_of(cid)
        zh, text = tips.get(st, ("", ""))
        j = stats.get(st) or stats.get(VARIANT.sub("", st)) or {}
        if j and not type_compatible(cid, j.get("type", "")):
            continue                                   # 这条悬停 / 数值属于同 stem 的另一类卡
        if not zh and not text and not j:
            continue
        details[cid] = {
            "title": zh or (j.get("title", {}) or {}).get("zh-Hans", ""),
            "text": text,
            "type": TYPE_ZH.get(j.get("type", ""), ""),
            "nation": NATION_ZH.get(j.get("faction", ""), ""),
            "rarity": RARITY_ZH.get(j.get("rarity", ""), ""),
            "cost": j.get("kredits", -1) if j else -1,
            "op": j.get("operationCost", -1) if j and j.get("type") in UNITS else -1,
            "atk": j.get("attack", -1) if j and j.get("type") in UNITS else -1,
            "def": j.get("defense", -1) if j and j.get("type") in UNITS else -1,
        }

    merge_project_db(details, all_ids, imp, site, stats, tips)

    # 卡名 → 卡牌 id（优先非变体、现行卡池里的那张）
    by_title = {}
    for st, cid in ours.items():
        zh = tips.get(st, ("", ""))[0]
        if not zh:
            continue
        j = stats.get(st)
        rank = (VARIANT.search(st) is not None or st.endswith("_vet"), j is None, bool(j and j.get("reserved")), cid)
        if zh not in by_title or rank < by_title[zh][0]:
            by_title[zh] = (rank, cid)

    # 现行可开发 / 随机卡池：网站数据中非 reserved、非“只能生成”的牌
    pool = []
    for st, j in stats.items():
        if st not in ours or VARIANT.search(st) or j.get("reserved") or j.get("set") == "OnlySpawnable":
            continue
        if "OnlySpawnable" in (j.get("attributes") or []):
            continue
        pool.append((st, j))

    def pick(nations=None, types=None, cost_max=None, cost_min=None, atk_max=None, rarity=None, title_has=None):
        out = []
        for st, j in pool:
            if nations and j["faction"] not in nations:
                continue
            if types and j["type"] not in types:
                continue
            if cost_max is not None and j.get("kredits", 99) > cost_max:
                continue
            if cost_min is not None and j.get("kredits", -1) < cost_min:
                continue
            if atk_max is not None and j.get("attack", 99) > atk_max:
                continue
            if rarity and j["rarity"] != rarity:
                continue
            if title_has and title_has not in tips.get(st, ("", ""))[0]:
                continue
            out.append(ours[st])
        seen, uniq = set(), []
        for c in out:                          # 同名卡（变体 / 老兵）只留一张
            t = details.get(c, {}).get("title", c)
            if t not in seen:
                seen.add(t)
                uniq.append(c)
        uniq.sort(key=lambda c: (details.get(c, {}).get("cost", 99), details.get(c, {}).get("title", c)))
        return uniq

    # 规则开发 / 随机加入：(候选, 范围说明)
    RULES = {
        "15_aufklarungs": (pick(["Germany"], ["countermeasure"]), "开发：德国反制"),
        "bomber_mafia": (pick(["USA"], ["bomber"]), "开发：美国轰炸机"),
        "ingenuity": (pick(["Britain", "USA"], ["bomber"]), "开发：英国或美国轰炸机"),
        "pams": (pick(["Britain"], ["order"], cost_max=4), "开发：花费 ≤4 的英国指令，加入卡组且花费为 0"),
        "sea_embargo": (pick(["Britain"], AIR, atk_max=2), "开发：攻击力 ≤2 的英国空军"),
        "blitz_doctrine": (pick(["Germany"], ["tank"]), "开发：德国轻型坦克（数据无轻/中/重之分，列出全部德国坦克）"),
        "contest_doctrine": (pick(["Germany"], ["tank"]), "开发：德国中型或重型坦克（列出全部德国坦克）"),
        "baker_street_irregulars": (pick(["Britain"], ["order"]), "开发：英国特种单位（无法细分）；有突击队时额外开发英国指令（列出英国指令）"),
        "13th_rifle_regiment": (pick(["Soviet"], ["infantry"]), "随机：苏联步兵"),
        "a_few_good_men": (pick(["USA"], UNITS, rarity="Elite"), "3 选 1：美国精英单位"),
        "heroes_of_the_soviet_union": (pick(["Soviet"], UNITS, rarity="Elite"), "3 选 1：苏联精英单位"),
        "his_majesty_chosen": (pick(["Britain"], UNITS, rarity="Elite"), "3 选 1：英国精英单位"),
        "reich_defenders": (pick(["Germany"], UNITS, rarity="Elite"), "3 选 1：德国精英单位"),
        "soul_of_old_japan": (pick(["Japan"], UNITS, rarity="Elite"), "3 选 1：日本精英单位"),
        "experimental_flight": (pick(["Japan"], AIR, rarity="Elite"), "随机：日本精英空军"),
        "ki_27_nate": (pick(["Japan"], UNITS, cost_max=1), "随机：花费 ≤1 的日本单位"),
        "allied_research_effort": (pick(["USA", "Britain"], UNITS + ORDERS, cost_min=7), "随机：花费 ≥7 的美国或英国指令 / 单位"),
        "cyclone_division": (pick(title_has="谢尔曼"), "谢尔曼"),
        "cyclone_division_vet": (pick(title_has="谢尔曼"), "随机：谢尔曼"),
        "p37los": (pick(["Poland"]), "随机：波兰流亡牌"),
        "spy_ring": (pick(title_has="研发"), "随机：研发"),
    }
    NOTES = {
        "air_land_sea": "开发：其自己卡组中的牌",
        "the_rock_of_gibraltar": "开发：你的卡组中的 1 张牌 + 其卡组中的 1 张牌",
        "betasom": "开发：海军牌（数据无法筛选）",
        "pilot_escape": "开发：其主国空军",
        "agency_africa": "随机：你的明牌的复制",
        "colossus": "随机：你卡组中 3 张指令的复制（洗入其卡组）",
        "cobelligerents": "你的 1 个单位（洗入其卡组）",
    }

    weather = sorted(ours[s] for s in ours if re.match(r"^(rain|storm|sunny)\d_", s) and not VARIANT.search(s))
    stage1 = [c for c in weather if re.search(r"_(rain|storm|sunny)1_", c)]
    weather = stage1 + [c for c in weather if c not in stage1]

    gens = {}
    for st, (zh, text) in tips.items():
        cid = ours.get(st)
        if not cid or not text:
            continue
        eff = text.split("\n\n")[0].replace("加入手中", "加入手牌")
        base = VARIANT.sub("", st)
        if st in RULES or base in RULES or st in NOTES or base in NOTES:
            cands, label = RULES.get(st) or RULES.get(base) or ([], NOTES.get(st) or NOTES.get(base))
            where = "deck" if ("加入卡组" in eff or "洗入" in eff) and "加入手牌" not in eff else "hand"
            fixed = [by_title[q][1] for q in re.findall(r"“([^”]+)”", eff) if q in by_title]
            gens[cid] = {"kind": "pool" if cands else "note", "where": where, "label": label,
                         "cands": fixed + [c for c in cands if c not in fixed]}
            continue
        if "预报" in eff and re.search(r"(^|[：。，])预报|并预报|，预报", eff):
            gens[cid] = {"kind": "forecast", "where": "hand",
                         "label": "预报：雨（薄雾→暴雨→骤雨→季风雨）/ 风暴（狂风→…→旋风）/ 晴（蓝天→热浪→丛林热→骄阳）",
                         "cands": weather}
            continue
        if not re.search(r"开发|加入手牌|洗入卡组|加入卡组", eff):
            continue
        names = [q for q in re.findall(r"“([^”]+)”", eff) if q in by_title]
        if not names:
            continue
        where = "deck" if re.search(r"洗入卡组|加入卡组", eff) and "加入手牌" not in eff else "hand"
        verb = "开发" if "开发" in eff else ("洗入卡组" if where == "deck" else "加入手牌")
        cands = []
        for q in names:
            if by_title[q][1] not in cands:
                cands.append(by_title[q][1])
        gens[cid] = {"kind": "fixed", "where": where, "label": verb + "：" + "、".join(dict.fromkeys(names)), "cands": cands}

    # 补充两个字段：
    #   shown：洗入 / 加入卡组且不是开发 → 游戏会把洗入的牌明示给双方（如巨人计算机），卡名对玩家可见
    #   count：一次结算生成几张（“开发 / 将 / 洗入 / 加入 / 选择 N 张”求和，至少 1），用于按本回合出牌顺序
    #          对齐“回合 × 1000 + 序号”的 id
    for st, (zh, text) in tips.items():
        cid = ours.get(st)
        if cid not in gens:
            continue
        eff = text.split("\n\n")[0].replace("加入手中", "加入手牌")
        g = gens[cid]
        g["shown"] = g["where"] == "deck" and "开发" not in eff
        e = eff.split("或")[0] if "抉择" in eff else eff                 # 抉择只算一个分支
        e = re.sub(r"“[^”]*”", "“”", e)                                   # 引号里是卡名 / 赋予的效果，不是本次生成
        e = re.sub(r"(抽|弃|有|每|部署)\s*\d+\s*张", "", e)              # 抽牌 / 弃牌 / 条件计数不是生成
        e = re.sub(r"从[^，。；]*?\d+\s*张", "", e)                       # “从 3 张…中选择 1 张”：候选池
        n = sum(int(x) for x in re.findall(r"(\d+)\s*张", e))
        g["count"] = max(1, n)

    out = os.path.join(APP, "data")
    json.dump(details, open(os.path.join(out, "card_details.json"), "w", encoding="utf-8"), ensure_ascii=False, indent=0, sort_keys=True)
    json.dump(gens, open(os.path.join(out, "generators.json"), "w", encoding="utf-8"), ensure_ascii=False, indent=1, sort_keys=True)
    kinds = {}
    for g in gens.values():
        kinds[g["kind"]] = kinds.get(g["kind"], 0) + 1
    print("details:", len(details), "generators:", len(gens), kinds)


if __name__ == "__main__":
    main()
