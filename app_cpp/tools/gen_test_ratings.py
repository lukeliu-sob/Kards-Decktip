"""生成一套测试用的竞技场评分方案（开发 / 测试选牌提示用，分数没有参考价值）。

读 app_cpp/assets/arena_pool.json（竞技场卡池），按卡名哈希给出确定的伪随机评分，写成评分文件格式
（docs/ARENA_RATINGS.md）。默认写到 app_cpp/live/arena/测试评分.json，记牌器“竞技场”页的方案列表里会出现“测试评分”。

  · 分数 = 稀有度基础分（标准 4 / 限定 5 / 特殊 6 / 精英 7）+ 哈希抖动（-2 ~ +3，步长 0.5）
  · 按张数分区间，后面的张数分数递减（便于验证“再选它是第几张”）：
      标准 [1,1] [2,3] [4,4]；限定 [1,1] [2,3]；特殊 [1,1] [2,2]；精英 [1,1]
  · 约 5% 的卡不评分（验证“未评分”）

用法：python app_cpp/tools/gen_test_ratings.py [--out 路径]
"""
import argparse
import hashlib
import json
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))   # app_cpp
POOL = os.path.join(ROOT, "assets", "arena_pool.json")
OUT = os.path.join(ROOT, "live", "arena", "测试评分.json")

BASE = {"Standard": 4, "Limited": 5, "Special": 6, "Elite": 7}
# 每档：(起, 止, 相对第 1 张的减分)
RANGES = {
    "Standard": [(1, 1, 0), (2, 3, 1), (4, 4, 2.5)],
    "Limited": [(1, 1, 0), (2, 3, 1)],
    "Special": [(1, 1, 0), (2, 2, 1.5)],
    "Elite": [(1, 1, 0)],
}


def h(card_id, salt):
    return int.from_bytes(hashlib.sha256((salt + card_id).encode("utf-8")).digest()[:4], "little")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=OUT, help="输出文件（默认 app_cpp/live/arena/测试评分.json）")
    a = ap.parse_args()
    with open(POOL, encoding="utf-8-sig") as f:
        pool = json.load(f)
    cards, rated = [], 0
    for c in pool["cards"]:
        rarity = c.get("rarity", "Standard")
        e = {"id": c["id"], "name": c["name"], "rarity": rarity, "nations": c.get("nations", []), "ratings": []}
        if h(c["id"], "skip") % 100 >= 5:
            first = BASE.get(rarity, 4) + (h(c["id"], "score") % 11) * 0.5 - 2
            e["ratings"] = [{"range": [lo, hi], "rating": max(0.5, first - dec)} for lo, hi, dec in RANGES.get(rarity, RANGES["Standard"])]
            rated += 1
        cards.append(e)
    out = {"meta": {"total": len(cards), "rated": rated, "source": "tools/gen_test_ratings.py（测试用评分）",
                    "format": "cards[].ratings: [{range: [A, B], rating: C}] = 第 A~B 张的评分为 C"},
           "cards": cards}
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(out, f, ensure_ascii=False, indent=1)
        f.write("\n")
    print(f"{a.out}: {rated}/{len(cards)} 张有评分")


if __name__ == "__main__":
    main()
