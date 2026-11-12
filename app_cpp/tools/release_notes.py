"""从 CHANGELOG.md 取出某个版本的段落作为发布说明：python app_cpp/tools/release_notes.py v2.7 [输出文件]

CI 打 tag 发布时调用；同时检查 tag 与 CMakeLists.txt 的版本号一致、该段存在且非空，任一不满足就以 1 退出。
不给输出文件时打印到标准输出。
"""

import io
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))


def fail(msg):
    print("[error] " + msg, file=sys.stderr)
    sys.exit(1)


def main():
    if len(sys.argv) not in (2, 3):
        fail("用法：release_notes.py <tag，如 v2.7> [输出文件]")
    m = re.fullmatch(r"[Vv](\d+)\.(\d+)", sys.argv[1].strip())
    if not m:
        fail("tag 应形如 v2.7：%s" % sys.argv[1])
    ver = "V%s.%s" % m.groups()

    cmake = io.open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8").read()
    cm = re.search(r"project\(KardsReplica VERSION (\d+)\.(\d+)", cmake)
    if not cm or "V%s.%s" % cm.groups() != ver:
        fail("tag %s 与 CMakeLists.txt 的版本号 %s 不一致（先运行 bump_version.py 再打 tag）"
             % (sys.argv[1], "V%s.%s" % cm.groups() if cm else "?"))

    log = io.open(os.path.join(ROOT, "CHANGELOG.md"), encoding="utf-8").read().replace("\r\n", "\n")
    sm = re.search(r"^## %s（[^）\n]*）\n" % re.escape(ver), log, re.M)
    if not sm:
        fail("CHANGELOG.md 里没有“## %s（日期）”段" % ver)
    nxt = log.find("\n## ", sm.end())
    body = log[sm.end(): nxt if nxt >= 0 else len(log)].strip()
    if not body:
        fail("CHANGELOG.md 的 %s 段是空的" % ver)

    if len(sys.argv) == 3:
        io.open(sys.argv[2], "w", encoding="utf-8", newline="\n").write(body + "\n")
    else:
        sys.stdout.reconfigure(encoding="utf-8")
        print(body)


if __name__ == "__main__":
    main()
