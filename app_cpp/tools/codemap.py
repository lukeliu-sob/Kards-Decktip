"""代码索引：按“文件 → 分节 → 符号”列出 reader.hpp / main.cpp / src/*.hpp 里的顶层定义，查询时给出 file:line。

用法：
  python app_cpp/tools/codemap.py <关键词> [...]   查符号：名字子串（不分大小写）或说明里的文字；
                                                 中文关键词先按 docs/GLOSSARY.md 展开成标识符再查
  python app_cpp/tools/codemap.py --file <文件名>  列一个文件的提纲（带行号、行数），文件名可只写一部分，如 counters
  python app_cpp/tools/codemap.py --long [N]       列超过 N 行（默认 150）的函数
  python app_cpp/tools/codemap.py --write          重新生成 docs/CODEMAP.md
  python app_cpp/tools/codemap.py --check          ctest codemap：docs/CODEMAP.md 是否最新、GLOSSARY.md 的标识符是否都存在

索引的是：命名空间作用域的函数 / 结构体 / 类 / 枚举 / using / 全局变量 / #define，结构体和类里的成员函数，
以及所有 `// ---- ` 分节注释（函数内的也算，例如自检里的 `// ---- 主题 ----`）。说明取定义上方紧挨着的注释或同行注释的第一句。
docs/CODEMAP.md 不含行号和行数（代码一改就漂移），只在增删 / 改名符号或改了说明注释时变化；要行号就用查询命令。
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
APP = ROOT / "app_cpp"
OUT = ROOT / "docs" / "CODEMAP.md"
GLOSSARY = ROOT / "docs" / "GLOSSARY.md"


def sources():
    """按 include 顺序：reader.hpp → main.cpp 里 #include "src/..." 的顺序 → main.cpp 本身。"""
    main = APP / "main.cpp"
    order = re.findall(r'^#include "src/([\w.]+)"', main.read_text(encoding="utf-8"), re.M)
    files = [APP / "reader.hpp"] + [APP / "src" / f for f in order]
    files += [p for p in sorted((APP / "src").glob("*.hpp")) if p not in files]   # main.cpp 里在后面 include 的
    files.append(main)
    return files


# ---------------------------------------------------------------- 解析

class Sym:
    __slots__ = ("file", "line", "end", "kind", "name", "scope", "desc", "section")

    def __init__(self, file, line, kind, name, scope, desc, section):
        self.file, self.line, self.end, self.kind = file, line, line, kind
        self.name, self.scope, self.desc, self.section = name, scope, desc, section

    @property
    def full(self):
        return f"{self.scope}::{self.name}" if self.scope else self.name

    @property
    def lines(self):
        return self.end - self.line + 1


KIND_ZH = {"func": "函数", "method": "成员函数", "struct": "结构体", "class": "类", "enum": "枚举", "using": "类型别名",
           "var": "全局", "define": "宏", "namespace": "命名空间", "section": "分节"}
CONTROL = {"if", "for", "while", "switch", "return", "else", "do", "catch", "try", "sizeof", "decltype", "static_assert"}


def blank_code(text):
    """把注释和字符串 / 字符字面量替换成空格（保留换行与长度），另返回每行的注释文字。"""
    out = list(text)
    comments = {}
    i, n, line = 0, len(text), 1

    def blank(a, b):
        for k in range(a, b):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
        elif text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            comments.setdefault(line, text[i + 2:j].strip())
            blank(i, j)
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            line += text.count("\n", i, j)
            blank(i, j)
            i = j
        elif c == "R" and text.startswith('"', i + 1) and not (i and (text[i - 1].isalnum() or text[i - 1] == "_")):
            m = re.match(r'R"([^(\s]*)\(', text[i:])
            if not m:
                i += 1
                continue
            j = text.find(")" + m.group(1) + '"', i)
            j = n if j < 0 else j + len(m.group(1)) + 2
            line += text.count("\n", i, j)
            blank(i + 1, j)
            i = j
        elif c in "\"'":
            if c == "'" and re.search(r"(?<![\w.])\d[\w']*$", text[max(0, i - 24):i]):   # 数字分隔符 1'000（L'x' 不是）
                i += 1
                continue
            j = i + 1
            while j < n and text[j] != c and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            blank(i + 1, j)
            i = j + 1
        else:
            i += 1
    return "".join(out), comments


def first_sentence(s, limit=70):
    s = s.strip().lstrip("-—=").strip()
    for sep in ("。", "；"):
        k = s.find(sep)
        if 0 < k:
            s = s[:k]
    return s if len(s) <= limit else s[:limit - 1] + "…"


def short(section):
    """分节注释的标题部分（到第一个“：”“（”“，”为止），查询结果里当标签用。"""
    t = re.split(r"[：（(，。；]", section, maxsplit=1)[0].strip()
    return t if len(t) <= 24 else t[:23] + "…"


def describe(lineno, comments, raw_lines):
    """同行注释优先，否则取上方紧挨着的整行注释块的第一行。"""
    own = comments.get(lineno)
    if own is not None and raw_lines[lineno - 1].split("//")[0].strip():
        return first_sentence(own)
    k = lineno - 1
    block = []
    while k >= 1 and raw_lines[k - 1].strip().startswith("//"):
        t = comments.get(k, "")
        if t.startswith("---- ") or t.startswith("===="):
            break
        block.append(t)
        k -= 1
    return first_sentence(block[-1]) if block else ""


def parse(path):
    text = path.read_text(encoding="utf-8")
    raw_lines = text.split("\n")
    code, comments = blank_code(text)
    rel = path.relative_to(ROOT).as_posix()
    syms = []
    section = ""
    # 分节注释（任何深度）
    for ln, c in sorted(comments.items()):
        if c.startswith("---- ") and raw_lines[ln - 1].strip().startswith("//"):
            syms.append(Sym(rel, ln, "section", "// " + c.rstrip(), "", "", ""))
    sec_lines = sorted((s.line, s.name) for s in syms if s.kind == "section" and not s.name.endswith("----"))

    def section_of(ln):
        cur = ""
        for l, name in sec_lines:
            if l > ln:
                break
            cur = name[len("// ---- "):]
        return cur

    # 预处理行：只记 #define，整行从代码里去掉
    lines = code.split("\n")
    cont = False
    for idx, l in enumerate(lines):
        if cont or l.lstrip().startswith("#"):
            m = re.match(r"\s*#\s*define\s+(\w+)", l)
            if m and not cont and not m.group(1).startswith("_") and m.group(1) not in ("WIN32_LEAN_AND_MEAN", "NOMINMAX"):
                syms.append(Sym(rel, idx + 1, "define", m.group(1), "", describe(idx + 1, comments, raw_lines), ""))
            cont = l.rstrip().endswith("\\")
            lines[idx] = " " * len(l)
    code = "\n".join(lines)

    # 作用域栈：(kind, name, sym)；kind ∈ top / ns / type / func / block
    stack = [("top", "", None)]
    buf_start = None      # 当前语句第一个非空字符所在行
    buf = []
    line = 1
    paren = 0

    def scope_name():
        return "::".join(n for k, n, _ in stack if k in ("ns", "type") and n and n != "kards")

    def sec(ln):
        """成员归到外层结构体所在的分节，避免结构体内部跨过别的分节注释时标错。"""
        for k, _, sym in stack:
            if k == "type" and sym is not None:
                return sym.section
        return section_of(ln)

    def classify_open(stmt, ln):
        """遇到 '{'：判断这是什么块，返回压栈项。"""
        s = " ".join(stmt.split())
        top = stack[-1][0]
        if top not in ("top", "ns", "type"):
            return ("block", "", None)
        m = re.match(r"(?:template\s*<.*>\s*)?(?:typedef\s+)?(struct|class|union)\s+(?:alignas\(\w+\)\s+)?(\w+)\b[^()=]*$", s)
        if m:
            sym = Sym(rel, ln, m.group(1) if m.group(1) != "union" else "struct", m.group(2), scope_name(),
                      describe(ln, comments, raw_lines), sec(ln))
            return ("type", m.group(2), sym)
        m = re.match(r"enum\s+(?:class\s+)?(\w+)", s)
        if m:
            return ("block", "", Sym(rel, ln, "enum", m.group(1), scope_name(), describe(ln, comments, raw_lines), sec(ln)))
        m = re.match(r"namespace\s+(\w+)\s*$", s)
        if m:
            sym = None if m.group(1) == "kards" else Sym(rel, ln, "namespace", m.group(1), scope_name(),
                                                        describe(ln, comments, raw_lines), sec(ln))
            return ("ns", m.group(1), sym)
        if s.startswith("namespace") or s.startswith("extern"):
            return ("ns", "", None)
        p = s.find("(")
        if p > 0 and "=" not in s[:p].replace("operator=", "").replace("==", ""):
            head = s[:p].rstrip()
            mo = re.search(r"(operator\s*\S+|~?\w+)$", head)
            # 定义头至少是“类型 名字”两段；结构体里允许只有名字（构造函数）
            two = bool(re.search(r"[\w>*&:]\s+[*&]*(operator\s*\S+|~?\w+)$", head))
            if mo and (two or top == "type"):
                name = mo.group(1).replace(" ", "")
                if name not in CONTROL and not name.isdigit() and not head.split()[0] in CONTROL:
                    kind = "method" if top == "type" else "func"
                    return ("func", name, Sym(rel, ln, kind, name, scope_name(), describe(ln, comments, raw_lines),
                                              sec(ln)))
        m = re.search(r"(\w+)\s*(?:\[[^\]]*\])*\s*=\s*$", s) or re.search(r"(\w+)\s*(?:\[[^\]]*\])*\s*$", s)
        if top != "type" and m and re.search(r"\w\s+[\w*&]*\s*" + m.group(1), s):
            return ("block", "", Sym(rel, ln, "var", m.group(1), scope_name(), describe(ln, comments, raw_lines), sec(ln)))
        return ("block", "", None)

    def classify_semicolon(stmt, ln):
        s = " ".join(stmt.split())
        top = stack[-1][0]
        if top not in ("top", "ns") or not s:
            return None
        m = re.match(r"using\s+(\w+)\s*=", s)
        if m:
            return Sym(rel, ln, "using", m.group(1), scope_name(), describe(ln, comments, raw_lines), sec(ln))
        if s.startswith(("using", "typedef", "template", "friend", "static_assert")) or re.match(r"(struct|class|enum)\s+\w+$", s):
            return None
        p = s.find("(")
        eq = s.find("=")
        if p >= 0 and (eq < 0 or p < eq):
            return None   # 函数声明 / 宏调用
        m = re.match(r"(?:(?:static|inline|const|constexpr|extern|thread_local|volatile)\s+)*[\w:<>,\s*&]+?[\s*&](\w+)\s*(?:\[[^\]]*\])*\s*(?:=|\{|$)", s)
        if m:
            return Sym(rel, ln, "var", m.group(1), scope_name(), describe(ln, comments, raw_lines), sec(ln))
        return None

    for ch in code:
        if ch == "\n":
            line += 1
            if buf:
                buf.append(" ")
            continue
        if ch == "(":
            paren += 1
        elif ch == ")":
            paren -= 1
        if ch == "{" and paren == 0:
            entry = classify_open("".join(buf), buf_start or line)
            if entry[2] is not None:
                syms.append(entry[2])
            stack.append(entry)
            buf, buf_start = [], None
        elif ch == "}" and paren == 0:
            if len(stack) > 1:
                k, n, sym = stack.pop()
                if sym is not None:
                    sym.end = line
            # 结构体 / 枚举 / 初始化列表之后的 ';' 不再当成新语句
            buf, buf_start = [], None
        elif ch == ";" and paren == 0:
            sym = classify_semicolon("".join(buf), buf_start or line)
            if sym is not None:
                syms.append(sym)
            buf, buf_start = [], None
        elif ch == ":" and paren == 0 and stack[-1][0] == "type" and re.fullmatch(r"\s*(public|private|protected)\s*", "".join(buf)):
            buf, buf_start = [], None
        else:
            if buf_start is None and not ch.isspace():
                buf_start = line
            if buf_start is not None:
                buf.append(ch)
    # 枚举 / 全局的结束行在块里已记；同一行定义的保持 end = line
    syms.sort(key=lambda s: (s.line, s.kind != "section"))
    return syms


def load_all():
    return [s for p in sources() for s in parse(p)]


# ---------------------------------------------------------------- 术语表

def load_glossary():
    """GLOSSARY.md 表格行 → [(中文词列表, 标识符列表, 原行)]。第一列中文（“ / ”分隔同义词），第二列反引号标识符。"""
    rows = []
    if not GLOSSARY.exists():
        return rows
    for no, line in enumerate(GLOSSARY.read_text(encoding="utf-8").splitlines(), 1):
        if not line.startswith("|") or line.startswith("| ---") or line.startswith("| 中文"):
            continue
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        if len(cells) < 2:
            continue
        zh = [w.strip() for w in re.split(r"\s*/\s*|、", cells[0]) if w.strip()]
        ids = re.findall(r"`([^`]+)`", cells[1])
        rows.append((zh, ids, no, cells))
    return rows


def expand(query, gloss):
    """中文关键词 → 术语表里对应的标识符（关键词是术语的子串、或术语是关键词的子串都算）。"""
    terms = []
    for zh, ids, _, _ in gloss:
        if any(query in w or w in query for w in zh):
            terms += ids
    return terms


# ---------------------------------------------------------------- 输出

def loc(s):
    return f"{s.file}:{s.line}"


def fmt(s, width=0):
    size = f"{s.lines} 行" if s.kind in ("func", "method", "struct", "class", "namespace") else ""
    sec = f"[{short(s.section)}]" if s.section else ""
    return f"{loc(s):<{width}}  {s.full}  {KIND_ZH[s.kind]} {size}  {sec}  {s.desc}".rstrip()


def search(words, syms, gloss):
    named = [s for s in syms if s.kind != "section"]
    hits = {}
    notes = []
    for w in words:
        terms = [w]
        if re.search(r"[^\x00-\x7f]", w):
            ex = expand(w, gloss)
            if ex:
                notes.append(f"“{w}” → " + " ".join(ex))
            terms += ex
        for t in terms:
            tl = t.lower().rstrip("*")
            for s in named:
                n = s.name.lower()
                score = 0
                if n == tl or s.full.lower() == tl:
                    score = 4
                elif n.startswith(tl):
                    score = 3
                elif tl in n or tl in s.full.lower():
                    score = 2
                elif t == w and (w in s.desc or w in s.section):
                    score = 1
                if score:
                    hits[id(s)] = (max(score, hits.get(id(s), (0, s))[0]), s)
        for s in syms:   # 分节注释也可以查
            if s.kind == "section" and any(t.lower() in s.name.lower() for t in terms):
                hits[id(s)] = (2, s)
    return notes, sorted(hits.values(), key=lambda x: (-x[0], x[1].file, x[1].line))


def outline(syms, file_filter=None, with_lines=True):
    out = []
    cur = None
    for s in syms:
        if file_filter and file_filter not in s.file:
            continue
        if s.file != cur:
            cur = s.file
            out.append(f"\n## {cur}\n" if not with_lines else f"\n== {cur}")
        if s.kind == "section":
            if with_lines:
                out.append(f"{s.line:>5}  {s.name}")
            else:
                out.append(f"\n**`{s.name}`**\n")
            continue
        if with_lines:
            ind = "    " if s.scope else "  "
            size = f"（{s.lines} 行）" if s.lines > 1 else ""
            out.append(f"{s.line:>5}{ind}{s.full} {KIND_ZH[s.kind]}{size}  {s.desc}".rstrip())
        else:
            ind = "  " if s.kind == "method" else ""
            if s.kind in ("var", "define") and not s.desc:   # 连续几个没有说明的全局 / 宏合成一行
                lead = f"- {KIND_ZH[s.kind]}："
                if out and out[-1].startswith(lead):
                    out[-1] += f" `{s.full}`"
                else:
                    out.append(f"{lead}`{s.full}`")
                continue
            desc = f" — {s.desc}" if s.desc else ""
            out.append(f"{ind}- `{s.full}` {KIND_ZH[s.kind]}{desc}")
    return "\n".join(out)


HEADER = """# 代码索引（生成文件）

由 `python app_cpp/tools/codemap.py --write` 生成，勿手改；ctest `codemap` 检查它是否最新。
按 include 顺序列出各文件的分节注释与符号，说明取自定义上方的注释（第一句）。
这里**不写行号**（代码一改就漂移）；要 `file:line` 和函数行数用查询命令：

```
python app_cpp/tools/codemap.py grave          名字 / 说明里的关键词；中文先按 GLOSSARY.md 展开
python app_cpp/tools/codemap.py --file counters  一个文件的提纲（带行号、行数）
python app_cpp/tools/codemap.py --long 150     超过 150 行的函数
```

中文功能名 ↔ 标识符见 [GLOSSARY.md](GLOSSARY.md)。全局变量只列命名空间作用域的；结构体字段不列（见 DATA_STRUCTURES.md）。
"""


def render(syms):
    return HEADER + outline(syms, with_lines=False).replace("\n\n\n", "\n\n") + "\n"


def check(syms):
    bad = 0
    want = render(syms)
    have = OUT.read_text(encoding="utf-8") if OUT.exists() else ""
    if have.replace("\r\n", "\n") != want:
        print("docs/CODEMAP.md 不是最新：运行 python app_cpp/tools/codemap.py --write")
        bad += 1
    src = "\n".join(p.read_text(encoding="utf-8") for p in sources())
    for zh, ids, no, _ in load_glossary():
        for ident in ids:
            pat = ident.rstrip("*")
            if not re.fullmatch(r"[\w:]+", pat):
                continue
            key = pat.split("::")[-1]
            ok = re.search(r"\b\w*" + re.escape(key), src)   # 与查询一致：标识符片段，按子串
            if not ok:
                print(f"docs/GLOSSARY.md:{no}: `{ident}` 在源码里找不到")
                bad += 1
    print(f"codemap: {len([s for s in syms if s.kind != 'section'])} 个符号，{'有问题' if bad else 'OK'}")
    return 1 if bad else 0


def main(argv):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    syms = load_all()
    if argv[0] == "--write":
        OUT.write_text(render(syms), encoding="utf-8", newline="\n")
        print(f"写入 {OUT.relative_to(ROOT).as_posix()}")
        return 0
    if argv[0] == "--check":
        return check(syms)
    if argv[0] == "--file":
        if len(argv) < 2:
            print("--file 需要文件名")
            return 2
        print(outline(syms, argv[1]).lstrip("\n"))
        return 0
    if argv[0] == "--long":
        n = int(argv[1]) if len(argv) > 1 else 150
        fs = sorted((s for s in syms if s.kind in ("func", "method") and s.lines > n), key=lambda s: -s.lines)
        w = max((len(loc(s)) for s in fs), default=0)
        for s in fs:
            print(fmt(s, w))
        return 0
    gloss = load_glossary()
    notes, hits = search(argv, syms, gloss)
    for n in notes:
        print(n)
    # 术语表里的字段名（结构体成员不进索引）：在源码里按文本找，列前几处
    named = [s.name.lower() for s in syms if s.kind != "section"]
    texts = {p.relative_to(ROOT).as_posix(): p.read_text(encoding="utf-8").split("\n") for p in sources()}
    for w in argv:
        for t in (expand(w, gloss) if re.search(r"[^\x00-\x7f]", w) else []):
            key = t.split(".")[-1].split("::")[-1]
            if any(key.lower() in n for n in named):
                continue
            pat = re.compile(r"\b" + re.escape(key) + r"\b")
            occ = [(f.endswith("selftest.hpp"), f, i) for f, ls in texts.items() for i, l in enumerate(ls, 1) if pat.search(l)]
            occ.sort()   # 自检里的用例排最后
            if occ:
                more = f" …共 {len(occ)} 处" if len(occ) > 5 else ""
                print(f"  {key}（字段 / 枚举值，按文本）：" + " ".join(f"{f}:{i}" for _, f, i in occ[:5]) + more)
    if not hits:
        print("没有找到；试试英文标识符片段，或在 docs/GLOSSARY.md 里补一条中文术语")
        return 1
    w = max(len(loc(s)) for _, s in hits[:60])
    for _, s in hits[:60]:
        print(fmt(s, w))
    if len(hits) > 60:
        print(f"…… 另有 {len(hits) - 60} 条，换更具体的关键词")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
