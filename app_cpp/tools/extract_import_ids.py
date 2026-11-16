"""从 kards 卡牌库（仓库外 ../kards/data/cards.db）取每张卡的卡组代码标识（2 字符 import_id），写 data/import_ids.json。

卡组代码格式（与游戏内“复制卡组”相同）：%%{主国}{盟国}|{1 张的卡};{2 张的卡};{3 张的卡};{4 张的卡}
每张卡写它的 2 字符 import_id、直接拼接；国家是 1 位数字（德 1 英 2 日 3 苏 4 美 5 法 6 意 7 波 8 芬 9，澳新写 a），不含总部。
记牌器的卡名是游戏内部名（card_unit_xxx）：按 card_rotation.game_id 对齐到 cards.card_id，对不上的去掉前缀直查 card_id。
平衡补丁不改变 import_id，只有新扩展上线后需要重跑（先在 kards 仓库回填 import_id / 轮换表）。

用法：python app_cpp/tools/extract_import_ids.py [cards.db]（默认 ../kards/data/cards.db，相对仓库根）
"""
import json
import os
import re
import sqlite3
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # app_cpp
REPO = os.path.dirname(ROOT)
DB = sys.argv[1] if len(sys.argv) > 1 else os.path.normpath(os.path.join(REPO, "..", "kards", "data", "cards.db"))
OUT = os.path.join(ROOT, "data", "import_ids.json")
CARDS_JSON = os.path.join(ROOT, "data", "cards.json")
DRAFT_JSON = os.path.join(ROOT, "data", "draft_pool.json")


def main():
    con = sqlite3.connect("file:" + DB.replace("\\", "/") + "?mode=ro", uri=True)
    by_card = {cid: imp for cid, imp in con.execute(
        "select card_id, import_id from cards where import_id is not null and import_id <> '' group by card_id")}
    out = {}
    for game_id, cid in con.execute("select game_id, card_id from card_rotation"):
        if cid in by_card:
            out[game_id] = by_card[cid]
    con.close()
    # 记牌器数据里有、轮换表里没有的卡名：去掉前缀直查 card_id
    names = set(json.load(open(CARDS_JSON, encoding="utf-8")))
    if os.path.isfile(DRAFT_JSON):
        names |= set(json.load(open(DRAFT_JSON, encoding="utf-8")).get("cards", {}))
    extra = 0
    for n in sorted(names):
        if n in out or n.startswith("card_location_"):
            continue
        stem = re.sub(r"^card_(unit|event)_", "", n)
        if stem in by_card:
            out[n] = by_card[stem]
            extra += 1
    bad = [k for k, v in out.items() if not re.fullmatch(r"[0-9A-Za-z]{2}", v)]
    if bad:
        sys.exit(f"import_id 不是 2 个字母数字：{bad[:5]}")
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        json.dump(dict(sorted(out.items())), f, ensure_ascii=False, indent=1)
        f.write("\n")
    miss = sorted(n for n in names if n not in out and not n.startswith("card_location_"))
    print(f"{OUT}: {len(out)} 张（其中去前缀匹配 {extra} 张）；记牌器卡名里没有代码的 {len(miss)} 个（多为衍生 / 非收藏卡）")


if __name__ == "__main__":
    main()
