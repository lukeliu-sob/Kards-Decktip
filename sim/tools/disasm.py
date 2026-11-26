"""用 sim 的精确解码器反汇编蓝图函数，打印成接近蓝图的伪代码。

用法：python sim/tools/disasm.py 类:函数 [类:函数 …]   （导出默认 app_cpp/live/sim_data.json，环境变量 KARDS_SIM_DATA 可改）
      python sim/tools/disasm.py --find 片段 [类 …]     在这些类（默认核心规则类，* 为全部类）的全部函数里找含该片段的伪代码行
"""
import os
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "sim"))

from kards_sim.data import Program, obj_class_name       # noqa: E402


def fmt(e):
    if not isinstance(e, tuple):
        return repr(e)
    k = e[0]
    if k in ("local", "inst", "default"):
        return str(e[1])
    if k in ("const", "name"):
        return repr(e[1])
    if k == "self":
        return "self"
    if k == "obj":
        return "obj(%s)" % obj_class_name(e[1] or "None")
    if k == "fcall":
        return "%s(%s)" % ((e[1] or "?").split(" ", 1)[-1].rsplit(".", 1)[-1], ", ".join(fmt(a) for a in e[2]))
    if k == "vcall":
        return "%s(%s)" % (e[1], ", ".join(fmt(a) for a in e[2]))
    if k == "ctx":
        return "%s.%s" % (fmt(e[1]), fmt(e[2]))
    if k == "smember":
        return "%s.%s" % (fmt(e[2]), e[1])
    if k in ("dyncast", "metacast"):
        return "cast<%s>(%s)" % (obj_class_name(e[1] or "?"), fmt(e[2]))
    if k in ("icast", "skip", "softobj"):
        return fmt(e[-1])
    if k == "primcast":
        return "cast%02x(%s)" % (e[1], fmt(e[2]))
    if k == "arrref":
        return "%s[%s]" % (fmt(e[1]), fmt(e[2]))
    if k == "structlit":
        return "%s{%s}" % (obj_class_name(e[1] or "?"), ", ".join(fmt(x) for x in e[2]))
    if k in ("arraylit", "setlit", "maplit"):
        return "[%s]" % ", ".join(fmt(x) for x in e[1])
    if k == "switch":
        return "switch(%s){%s; default %s}" % (fmt(e[1]), ", ".join("%s: %s" % (fmt(a), fmt(b)) for a, b in e[2]), fmt(e[3]))
    if k == "vec":
        return repr(e[1])
    if k == "mccall":
        return "broadcast %s(%s)" % (fmt(e[2]), ", ".join(fmt(a) for a in e[3]))
    if k == "idelegate":
        return "delegate(%s)" % e[1]
    if k == "nothing":
        return "∅"
    return str(e)


def stmt(s):
    k = s[0]
    if k == "let":
        return "%s = %s" % (fmt(s[1]), fmt(s[2]))
    if k == "letp":
        return "[persistent] %s = %s" % (s[1], fmt(s[2]))
    if k == "expr":
        return fmt(s[1])
    if k == "jifnot":
        return "if not %s goto %d" % (fmt(s[1]), s[2])
    if k == "jump":
        return "goto %d" % s[1]
    if k == "push":
        return "push %d" % s[1]
    if k == "popifnot":
        return "pop if not %s" % fmt(s[1])
    if k == "cjump":
        return "goto %s" % fmt(s[1])
    if k in ("setarray", "setset", "setmap"):
        return "%s = [%s]" % (fmt(s[1]), ", ".join(fmt(x) for x in s[2]))
    if k in ("mcadd", "mcremove"):
        return "%s %s= %s" % (fmt(s[1]), "+" if k == "mcadd" else "-", fmt(s[2]))
    if k == "bind":
        return "%s = bind(%s, %s)" % (fmt(s[2]), fmt(s[3]), s[1])
    return k


CORE = ["BP_CardFunctions_C", "BP_Logic_C", "BP_OnlineMatch_C", "BP_GameState_Battle_C", "MatchController_C", "UtilityFunctions_C"]


def find(prog, needle, classes):
    """--find：在这些类的全部函数里找含 needle 的伪代码行"""
    for cn in (list(prog.classes) if classes == ["*"] else classes or CORE):
        for fn, f in prog.classes[cn].funcs.items():
            for off, s in (f.code[0] if f.code else []):
                line = stmt(s)
                if needle in line:
                    print("%s.%s @%d  %s" % (cn, fn, off, line))


def main():
    prog = Program(os.environ.get("KARDS_SIM_DATA", os.path.join(ROOT, "app_cpp", "live", "sim_data.json")))
    if sys.argv[1:2] == ["--find"]:
        find(prog, sys.argv[2], sys.argv[3:])
        return
    for spec in sys.argv[1:]:
        cn, fn = spec.split(":", 1)
        f = prog.classes[cn].funcs[fn]
        print("=== %s.%s  flags=%x  params=%s" % (cn, fn, f.flags, [p.name for p in f.params]))
        for off, s in f.code[0]:
            print("%7d  %s" % (off, stmt(s)))


if __name__ == "__main__":
    main()
