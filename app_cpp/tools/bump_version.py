"""推进版本号：python app_cpp/tools/bump_version.py 2.7 [--dry-run] [--allow-empty]

一次改好发版涉及的所有文件：
  CMakeLists.txt     project(KardsReplica VERSION x.y)（版本号唯一来源，生成 app_version.h）
  README.md          顶部“当前版本：**Vx.y**”
  CHANGELOG.md       “## 未发布”段改名为“## Vx.y（日期）”，上方新开一个空的“## 未发布”
  docs/BACKLOG.md    “完成版本”为“未发布”的条目改成 Vx.y

只改文件，不提交、不打 tag。改完后：build.cmd package → 检查 → git commit → git tag vx.y。
"""

import argparse
import datetime
import io
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
CMAKE = os.path.join(ROOT, "CMakeLists.txt")
README = os.path.join(ROOT, "README.md")
CHANGELOG = os.path.join(ROOT, "CHANGELOG.md")
BACKLOG = os.path.join(ROOT, "docs", "BACKLOG.md")

RE_CMAKE = re.compile(r"(project\(KardsReplica VERSION )(\d+)\.(\d+)")
RE_README = re.compile(r"当前版本：\*\*V(\d+)\.(\d+)\*\*")
UNRELEASED = "## 未发布"


def load(path):
    """读文件，统一成 LF；返回 (文本, 原来是否 CRLF)。"""
    raw = io.open(path, encoding="utf-8", newline="").read()
    return raw.replace("\r\n", "\n"), "\r\n" in raw


def save(path, text, crlf, dry):
    if dry:
        return
    if crlf:
        text = text.replace("\n", "\r\n")
    io.open(path, "w", encoding="utf-8", newline="").write(text)


def fail(msg):
    print("[error] " + msg)
    sys.exit(1)


def main():
    ap = argparse.ArgumentParser(description="推进版本号（CMakeLists / README / CHANGELOG / BACKLOG）")
    ap.add_argument("version", help="新版本号，如 2.7 或 V2.7")
    ap.add_argument("--dry-run", action="store_true", help="只检查并打印将要做的改动，不写文件")
    ap.add_argument("--allow-empty", action="store_true", help="CHANGELOG“未发布”段为空时也继续")
    args = ap.parse_args()

    m = re.fullmatch(r"[Vv]?(\d+)\.(\d+)", args.version.strip())
    if not m:
        fail("版本号格式应为 x.y，例如 2.7")
    new = (int(m.group(1)), int(m.group(2)))
    tag = "V%d.%d" % new

    # ---- CMakeLists.txt：当前版本，且新版本必须更大
    cmake, cmake_crlf = load(CMAKE)
    cm = RE_CMAKE.search(cmake)
    if not cm:
        fail("CMakeLists.txt 里没找到 project(KardsReplica VERSION x.y)")
    cur = (int(cm.group(2)), int(cm.group(3)))
    if new <= cur:
        fail("新版本 %s 不大于当前版本 V%d.%d" % (tag, *cur))

    # ---- README.md：必须与 CMake 一致（否则说明之前有人手改过）
    readme, readme_crlf = load(README)
    rm = RE_README.search(readme)
    if not rm:
        fail("README.md 里没找到“当前版本：**Vx.y**”")
    if (int(rm.group(1)), int(rm.group(2))) != cur:
        fail("README.md（V%s.%s）与 CMakeLists.txt（V%d.%d）不一致，先手动对齐" % (rm.group(1), rm.group(2), *cur))

    # ---- CHANGELOG.md：“未发布”段要有内容
    log, log_crlf = load(CHANGELOG)
    pos = log.find("\n" + UNRELEASED + "\n")
    if pos < 0:
        fail("CHANGELOG.md 里没找到“%s”段" % UNRELEASED)
    body_start = pos + len(UNRELEASED) + 2
    nxt = log.find("\n## ", body_start)
    body = log[body_start: nxt if nxt >= 0 else len(log)]
    if not body.strip() and not args.allow_empty:
        fail("CHANGELOG.md“未发布”段是空的：先写本版本的变化（或加 --allow-empty）")
    if ("\n## %s（" % tag) in log:
        fail("CHANGELOG.md 里已经有 %s 段" % tag)

    # ---- 生成新内容
    today = datetime.date.today().isoformat()
    cmake2 = RE_CMAKE.sub(lambda x: "%s%d.%d" % (x.group(1), *new), cmake, count=1)
    readme2 = RE_README.sub("当前版本：**%s**" % tag, readme, count=1)
    log2 = log[:pos] + "\n%s\n\n## %s（%s）\n" % (UNRELEASED, tag, today) + log[body_start:]
    backlog, backlog_crlf = load(BACKLOG)
    backlog2, n_items = re.subn(r"\|\s*未发布\s*\|", "| %s |" % tag, backlog)

    dry = args.dry_run
    save(CMAKE, cmake2, cmake_crlf, dry)
    save(README, readme2, readme_crlf, dry)
    save(CHANGELOG, log2, log_crlf, dry)
    save(BACKLOG, backlog2, backlog_crlf, dry)

    print("%sV%d.%d -> %s" % ("[dry-run] " if dry else "", cur[0], cur[1], tag))
    print("  CMakeLists.txt / README.md：版本号")
    print("  CHANGELOG.md：“未发布”段 -> %s（%s）" % (tag, today))
    print("  docs/BACKLOG.md：%d 个条目的完成版本 -> %s" % (n_items, tag))
    if not dry:
        print("下一步：app_cpp\\build.cmd package → 检查 dist\\Kards-Decktip-%s.zip → git commit → git tag v%d.%d" % (tag, *new))


if __name__ == "__main__":
    main()
