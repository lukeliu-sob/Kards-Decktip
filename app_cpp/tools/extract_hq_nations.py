"""从游戏导出（KardsTip.exe --dump-card-data 的 card_data.json）取全部总部卡（card_location_*）的国家，写 data/hq_nations.json。

竞技场选牌提示在选总部（= 选国家）那一轮按总部的国家给出国家评分；card_details.json 里总部卡没有国家，所以单独取。
值是 EFactionEnum（1 德国 2 英国 3 日本 4 苏联 5 美国 6 法国 7 意大利 8 波兰 9 芬兰 10 澳新）；中立 / 没有国家的不写。

用法：python app_cpp/tools/extract_hq_nations.py [card_data.json]（默认 app_cpp/live/card_data.json）
"""
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # app_cpp
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "live", "card_data.json")
OUT = os.path.join(ROOT, "data", "hq_nations.json")


def main():
    with open(SRC, encoding="utf-8-sig") as f:
        classes = json.load(f)["classes"]
    out = {}
    for c in classes.values():
        card = c.get("card") or {}
        name = card.get("name", "")
        if name.startswith("card_location_") and 1 <= card.get("faction", 0) <= 10:
            out[name] = card["faction"]
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        json.dump(dict(sorted(out.items())), f, ensure_ascii=False, indent=1)
        f.write("\n")
    print(f"{OUT}: {len(out)} 张总部卡")


if __name__ == "__main__":
    main()
