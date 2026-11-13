"""卡牌蓝图字节码 → data/unit_pool.json：“消灭 1 个友方单位，随机加入 1 个花费相关的单位”类卡牌（乌拉尔类）的候选池数据。

乌拉尔工厂（+1）/ 红色旗帜（+2）/ 改装（坦克 → +3 同国坦克）/ 同仇敌忾（步兵 → 同花费苏联坦克）的结果取决于被指向的单位，
不能像 generators.json 那样离线列出候选，所以这里导出两样东西，运行时按目标单位过滤：
  · sources：来源卡的规则，从字节码读出：
      - 随机函数（遍历 GetAllActiveStaticCards 并 GetRandomCard）里：
          花费  KreditsToSpawn = Add_IntInt(目标.getAndDecryptKredit, N)  或  KreditsToCheck = 目标.getAndDecryptKredit（N = 0）
          国家  FactionToSpawn = tmpTarget.faction（同目标，-1） 或  FactionToCheck = <常量>（固定国家）
          类型  循环体里的 IsUnit / IsTank / IsInfantry …（result_type：0 = 任意单位，否则 ETypeEnum）
      - CanPlayFromHand 里对目标的类型判断（target_type：0 = 任意友方单位）
  · units：全部单位卡（IsUnit）的 国家枚举 / 类型 / 卡面花费 / 是否在 GetAllActiveStaticCards(false, ·) 里 / 是否 reserved。
  · countermeasures：卡池里（GetAllActiveStaticCards）的全部反制（Type = 11）的 国家枚举 / 卡面花费 / 是否 reserved，
    反制提示按对方的国家列出可能触发的反制（只开发可得的如“惩戒”不在卡池里，不收）。

一次性数据提取（结果提交在 data/ 里），在 --dump-card-data 之后运行：
  python app_cpp/tools/extract_unit_pool.py [card_data.json]
然后 python app_cpp/gen_data_inc.py（构建时 CMake 也会自动运行）。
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

OUT = os.path.join(APP, "data", "unit_pool.json")
TYPE_FN = {"IsTank": 3, "IsFighter": 4, "IsBomber": 5, "IsInfantry": 6, "IsArtillery": 7}
RE_ADD = re.compile(r"^Kredits(?:ToSpawn|ToCheck) = (\w+)$")
RE_DELTA = re.compile(r"^(\w+) = Add_IntInt\(CallFunc_getAndDecryptKredit_decryptedKredit\w*, (\d+)\)$")
RE_FAC_CONST = re.compile(r"^Faction(?:ToSpawn|ToCheck) = (\d+)$")
RE_TYPE = re.compile(r"\.(Is\w+)\(")


def decode(f, sym):
    try:
        return [kismet.fmt(s) for _, s in kismet.decode(f["hex"], {int(k): v for k, v in f["names"].items()}, sym)]
    except (kismet.KismetError, IndexError, ValueError):
        return None


def source_rule(cls, sym):
    """符合乌拉尔类模式时返回 {delta, faction, result_type, target_type}，否则 None"""
    funcs = cls.get("funcs", {})
    rule = None
    for f in funcs.values():
        names = f.get("names", {}).values()
        if "GetAllActiveStaticCards" not in names or "GetRandomCard" not in names:
            continue
        lines = decode(f, sym)
        if not lines or not any("tmpTarget.getAndDecryptKredit" in t for t in lines):
            continue
        adds = {m.group(1): int(m.group(2)) for m in (RE_DELTA.match(t) for t in lines) if m}
        delta = None
        for t in lines:
            m = RE_ADD.match(t)
            if m:
                v = m.group(1)
                delta = adds.get(v, 0 if v.startswith("CallFunc_getAndDecryptKredit") else None)
        if delta is None:
            continue
        faction = None
        for t in lines:
            if re.match(r"^Faction(?:ToSpawn|ToCheck) = tmpTarget\.faction$", t):
                faction = -1
            m = RE_FAC_CONST.match(t)
            if m:
                faction = int(m.group(1))
        if faction is None:
            continue
        result = 0
        for t in lines:
            m = RE_TYPE.search(t)
            if m and t.startswith("tmpLoopCard.") and m.group(1) in TYPE_FN:
                result = TYPE_FN[m.group(1)]
        rule = {"delta": delta, "faction": faction, "result_type": result}
        break
    if rule is None:
        return None
    target = 0
    cp = funcs.get("CanPlayFromHand")
    for t in (decode(cp, sym) or []) if cp else []:
        m = RE_TYPE.search(t)
        if m and m.group(1) in TYPE_FN and re.match(r"^\w*[Tt]arget\.", t):
            target = TYPE_FN[m.group(1)]
    rule["target_type"] = target
    return rule


def main():
    dump = sys.argv[1] if len(sys.argv) > 1 else os.path.join(APP, "live", "card_data.json")
    d = json.load(open(dump, encoding="utf-8"))
    sym = {int(k, 16): v for k, v in d["sym"].items()}
    classes = d["classes"]
    cards = [kp.Card(v["card"]) for v in classes.values() if "card" in v]
    active = {c["name"] for c in kp.active_static_cards(cards, False, True)}
    units = {}
    for c in cards:
        if c["type"] not in kp.UNIT_TYPES:
            continue
        units[c["name"]] = {"faction": c["faction"], "type": c["type"], "cost": c["kredits"],
                            "active": 1 if c["name"] in active else 0, "reserved": 1 if c["reserved"] == 1 else 0}
    counters = {}
    for c in cards:
        if c["type"] == kp.TYPE_COUNTERMEASURE and c["name"] in active:
            counters[c["name"]] = {"faction": c["faction"], "cost": c["kredits"], "reserved": 1 if c["reserved"] == 1 else 0}
    sources = {}
    for cls in classes.values():
        card = cls.get("card", {})
        if not card.get("name") or card["name"] not in active:      # 只要卡池里的（战役版等不收）
            continue
        r = source_rule(cls, sym)
        if r is not None:
            r["reserved"] = 1 if card.get("reserved") == 1 else 0
            sources[card["name"]] = r
    out = {"sources": dict(sorted(sources.items())), "units": dict(sorted(units.items())),
           "countermeasures": dict(sorted(counters.items()))}
    with open(OUT, "w", encoding="utf-8", newline="\n") as f:
        json.dump(out, f, ensure_ascii=False, indent=1)
        f.write("\n")
    for k, v in out["sources"].items():
        print(k, v)
    print("units: %d (active %d)" % (len(units), sum(u["active"] for u in units.values())))
    print("countermeasures: %d" % len(counters))


if __name__ == "__main__":
    main()
