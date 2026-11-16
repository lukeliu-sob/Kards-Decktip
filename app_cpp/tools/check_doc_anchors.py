"""检查文档里引用的代码分节注释在源码中确实存在。

CLAUDE.md、README.md 与 docs/*.md 用反引号引用分节注释（形如 `// ---- tracker filter`），读者照原样 Grep 定位。
这里确认每个引用都能在 app_cpp/ 的源码里找到一行以它开头的注释（允许分节注释在引用之后还有说明文字）。
`// ---- 主题 ----`、含 `<` 的写法是格式说明而不是具体分节，跳过。

用法：python app_cpp/tools/check_doc_anchors.py   （ctest 里的 doc_anchors 测试；有缺失时退出码 1）
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
DOCS = [ROOT / "CLAUDE.md", ROOT / "README.md", *sorted((ROOT / "docs").glob("*.md"))]
SOURCES = [*sorted((ROOT / "app_cpp").glob("*.cpp")), *sorted((ROOT / "app_cpp").glob("*.hpp")),
           *sorted((ROOT / "app_cpp" / "src").glob("*.hpp"))]
ANCHOR = re.compile(r"`(// ---- [^`]+)`")


def main() -> int:
    sys.stdout.reconfigure(errors="replace")
    heads = []
    for src in SOURCES:
        for line in src.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line.startswith("// ---- "):
                heads.append(line)
    missing = []
    total = 0
    for doc in DOCS:
        if not doc.exists():
            continue
        for no, line in enumerate(doc.read_text(encoding="utf-8").splitlines(), 1):
            for ref in ANCHOR.findall(line):
                ref = ref.rstrip()
                if ref == "// ---- 主题 ----" or "<" in ref:
                    continue
                total += 1
                if not any(h.startswith(ref) for h in heads):
                    missing.append(f"{doc.relative_to(ROOT)}:{no}: {ref}")
    for m in missing:
        print("MISSING", m)
    print(f"doc anchors: {total - len(missing)}/{total} found")
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
