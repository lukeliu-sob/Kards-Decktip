"""把使用说明追加进发布包：python app_cpp/tools/zip_add_guide.py <包.zip> <使用说明.txt>

不交给 CPack 打：CPack（libarchive）在 Windows 上按本机代码页写 zip 里的文件名、且不置 UTF-8 标志，
中文系统上写成 GBK，英文系统（CI）上中文写不进去，换台机器解压就乱码。zipfile 写非 ASCII 文件名时
按 UTF-8 写并置标志（通用位 bit 11），资源管理器、7-Zip 都能正确显示。时间戳取包里第一条的时间。
由 CPack 打包后的脚本 cpack_post.cmake 调用。
"""

import os
import sys
import zipfile


def main():
    if len(sys.argv) != 3:
        print("用法：zip_add_guide.py <包.zip> <使用说明.txt>", file=sys.stderr)
        return 1
    pkg, guide = sys.argv[1], sys.argv[2]
    name = os.path.basename(guide)
    with zipfile.ZipFile(pkg, "a") as z:
        infos = z.infolist()
        if not infos:
            print("[error] 空包：" + pkg, file=sys.stderr)
            return 1
        if any(i.filename == name for i in infos):
            print("[error] 包里已经有 %s" % name, file=sys.stderr)
            return 1
        zi = zipfile.ZipInfo(name, infos[0].date_time)
        zi.compress_type = zipfile.ZIP_DEFLATED
        zi.external_attr = 0o100644 << 16
        with open(guide, "rb") as f:
            z.writestr(zi, f.read())
    print("[ok] %s：已加入 %s" % (pkg, name))
    return 0


if __name__ == "__main__":
    sys.exit(main())
