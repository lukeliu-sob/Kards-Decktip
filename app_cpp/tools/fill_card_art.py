"""用 assets/cards_by_set（网站卡面 AVIF）补全 assets/cards 里缺失的卡图缩略图。

一次性素材处理（结果 PNG 提交在 assets/cards 里，构建 / 运行时不需要本脚本，也不需要 AVIF 解码）：
  python tools/fill_card_art.py            实际写入缺失的 PNG
  python tools/fill_card_art.py --dry-run  只打印匹配结果，不写文件
  python tools/fill_card_art.py --check    用已有 PNG 估计各匹配方式的准确率（不写文件）

输入：
  data/cards.json, data/card_details.json   游戏内部 id（card_unit_xxx / card_event_xxx）、中文卡名、国家
  assets/db/cards.db                        cards(card_id=网站 id, nation, set_name, card_type, name_zh)
  assets/cards_by_set/<set>/<nation>/<网站 id>.avif   500×702 完整卡面
输出：
  assets/cards/<内部 id>.png   128×128，只写原来没有的（不覆盖已有卡图）

内部 id 与网站 id 不是同一套命名，依次尝试（都要求类型兼容：card_unit_ ↔ 单位，card_event_ ↔ 指令 / 反制）：
  stem 完全一致 → 去变体后缀（_vet / _bal / _cam… ）→ 拼写归一唯一 → 辅音骨架唯一 → 中文卡名唯一（国家相同优先）。
缩略图与已有卡图一致：卡面插画区域（避开标题栏 / 费用角标 / 国旗 / 数值徽章）拉伸成正方形。
"""

import json
import os
import re
import shutil
import sqlite3
import sys

from PIL import Image   # Pillow ≥ 11.3 自带 AVIF 解码

HERE = os.path.dirname(os.path.abspath(__file__))
APP = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, HERE)
from extract_card_details import norm_key, stem_of, type_compatible, VARIANT_ANY, NATION_ZH  # noqa: E402

DB = os.path.join(APP, "assets", "db", "cards.db")
SRC_DIR = os.path.join(APP, "assets", "cards_by_set")
OUT_DIR = os.path.join(APP, "assets", "cards")
SIZE = 128
# 500×702 卡面里的插画区域（left, top, right, bottom），按卡面尺寸等比换算
CROP_UNIT = (16, 95, 484, 466)    # 标题栏之下、攻防徽章之上
CROP_ORDER = (10, 95, 490, 440)   # 费用角标 / 国旗之下、“!” 图标之上
UNITS = ("infantry", "tank", "artillery", "fighter", "bomber")
NATION_EN = {zh: en.lower() for en, zh in NATION_ZH.items()}


def skel_key(s: str) -> str:
    """辅音骨架：去掉 a e o u（网站 id 会丢掉带重音的字母：régiment → rgiment、Kōfu → kfu）。
    保留 i：罗马数字型号（panzer_ii_f / panzer_iiif、matilda_mk_iii / matilda_mk_ii）不能混同。"""
    return re.sub(r"[aeou]", "", norm_key(s))


def digits(s: str) -> str:
    return re.sub(r"[^0-9]", "", s)


def load_rows():
    con = sqlite3.connect("file:" + DB + "?mode=ro", uri=True)
    rows = {}
    for cid, nation, set_name, ctype, name_zh in con.execute(
            "select card_id, nation, set_name, card_type, name_zh from cards"):
        path = os.path.join(SRC_DIR, set_name, nation, cid + ".avif")
        if os.path.isfile(path):
            rows[cid] = {"nation": nation, "type": ctype, "zh": name_zh or "", "path": path}
    return rows


def build_matcher(rows, titles, nations):
    by_norm, by_skel, by_zh = {}, {}, {}
    for k, r in rows.items():
        by_norm.setdefault(norm_key(k), []).append(k)
        by_skel.setdefault(skel_key(k), []).append(k)
        if r["zh"]:
            by_zh.setdefault(r["zh"], []).append(k)

    def match(cid, skip_stem=False):
        ok = lambda k: k in rows and type_compatible(cid, rows[k]["type"])
        st = stem_of(cid)
        base = VARIANT_ANY.sub("", st)
        # 模糊匹配时编号必须一致（1st_recon 与 7th_recon 中文名相同，但不是同一张牌）
        fuzzy_ok = lambda k: ok(k) and digits(k) == digits(base)
        if not skip_stem:
            for how, k in (("stem", st), ("variant", base)):
                if ok(k):
                    return k, how
            for how, idx, key in (("norm", by_norm, norm_key(base)), ("skel", by_skel, skel_key(base))):
                hit = [k for k in idx.get(key, []) if fuzzy_ok(k)]
                if len(hit) == 1:
                    return hit[0], how
        # 中文卡名相同时，只在两边都带编号且不一致时排除（rain1_mist ↔ mist 这类序号前缀放行）
        title_ok = lambda k: ok(k) and (not digits(k) or not digits(base) or digits(k) == digits(base))
        hit = [k for k in by_zh.get(titles.get(cid, ""), []) if title_ok(k)]
        nat = NATION_EN.get(nations.get(cid, ""), "")
        if len(hit) > 1 and nat:
            hit = [k for k in hit if rows[k]["nation"] == nat]
        if len(hit) == 1:
            return hit[0], "title"
        # 变体（_bal / 末尾序号 deluge2）沿用本体内部 id 的匹配结果
        for sib in (VARIANT_ANY.sub("", cid), re.sub(r"\d+$", "", cid)):
            if sib != cid and sib in titles:
                k, how = match(sib, skip_stem)
                if k:
                    return k, "sibling"
        return None, ""
    return match


def thumb(path, ctype):
    im = Image.open(path).convert("RGB")
    box = CROP_UNIT if ctype in UNITS else CROP_ORDER
    sx, sy = im.width / 500, im.height / 702
    box = (round(box[0] * sx), round(box[1] * sy), round(box[2] * sx), round(box[3] * sy))
    return im.crop(box).resize((SIZE, SIZE), Image.LANCZOS)


def main():
    dry = "--dry-run" in sys.argv
    check = "--check" in sys.argv
    with open(os.path.join(APP, "data", "cards.json"), encoding="utf-8") as f:
        titles = json.load(f)
    with open(os.path.join(APP, "data", "card_details.json"), encoding="utf-8") as f:
        details = json.load(f)
    nations = {}
    for k, d in details.items():
        if d.get("title"):
            titles.setdefault(k, d["title"])
        nations[k] = d.get("nation", "")
    rows = load_rows()
    match = build_matcher(rows, titles, nations)
    have = {f[:-4] for f in os.listdir(OUT_DIR) if f.endswith(".png")}
    ids = sorted(k for k in titles if k.startswith(("card_unit_", "card_event_")))

    if check:
        # 已有卡图的 id：stem 直配视为标准答案，看中文卡名匹配与之是否一致
        agree = differ = 0
        for cid in ids:
            if cid not in have or stem_of(cid) not in rows:
                continue
            k, how = match(cid, skip_stem=True)
            if not k:
                continue
            if k == stem_of(cid):
                agree += 1
            else:
                differ += 1
                print(f"title-match differs: {cid} -> {k} (stem says {stem_of(cid)})")
        print(f"title match: agree {agree}, differ {differ}")
        return

    stats, missing = {}, []
    for cid in ids:
        if cid in have:
            continue
        # 变体的本体已有卡图：直接复用，与本体保持一致
        sib = next((x for x in (VARIANT_ANY.sub("", cid), re.sub(r"\d+$", "", cid)) if x != cid and x in have), None)
        if sib:
            stats["copy"] = stats.get("copy", 0) + 1
            if dry:
                print(f"copy     {cid} <- {sib}.png")
            else:
                shutil.copyfile(os.path.join(OUT_DIR, sib + ".png"), os.path.join(OUT_DIR, cid + ".png"))
            continue
        k, how = match(cid)
        if not k:
            missing.append(cid)
            continue
        stats[how] = stats.get(how, 0) + 1
        if dry:
            print(f"{how:8} {cid} <- {os.path.relpath(rows[k]['path'], SRC_DIR)}")
        else:
            thumb(rows[k]["path"], rows[k]["type"]).save(os.path.join(OUT_DIR, cid + ".png"), optimize=True)
    print(("would write" if dry else "wrote"), sum(stats.values()), "art:", stats)
    print("still missing", len(missing))
    if dry:
        print("  " + "\n  ".join(missing))


if __name__ == "__main__":
    main()
