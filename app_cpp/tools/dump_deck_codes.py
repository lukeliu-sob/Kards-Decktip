"""研究工具（B-054）：从运行中的游戏读出完整的“两字母卡牌标识 → 卡名”表，写成 JSON（离线模拟器解析动作参数用）。

data/import_ids.json 来自外部收藏数据库，缺局内衍生的变体卡（如 card_event_rain2_deluge3）。游戏的
CardLibrary.TryGetCardTypeFromDeckCode 查的是 CardLibrary 实例 +0x5B0 处的 TMap<FString, FString>（2026-11-19 反汇编，
game_build eecda7efaba911a6；偏移不在反射里，游戏更新后要重新核对）。

用法：python app_cpp/tools/dump_deck_codes.py <CardLibrary 实例地址 hex> [输出.json]
实例地址：KardsTip.exe --diag-value CardLibrary myCards（取 num 不为 0 的那一行的 @地址）
"""
import ctypes
import ctypes.wintypes as W
import json
import struct
import subprocess
import sys

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
k32.OpenProcess.restype = W.HANDLE
k32.ReadProcessMemory.argtypes = [W.HANDLE, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)]
MAP_OFFSET = 0x5B0
STRIDE = 40                      # TPair<FString, FString> + HashNextId + HashIndex


def pid():
    out = subprocess.run(["tasklist", "/fo", "csv", "/nh"], capture_output=True, text=True).stdout
    for ln in out.splitlines():
        p = [x.strip('"') for x in ln.split('","')]
        if p and p[0].lower() == "kards-win64-shipping.exe":
            return int(p[1])
    raise SystemExit("游戏没在运行")


def main():
    h = k32.OpenProcess(0x0010 | 0x0400, False, pid())

    def rd(a, n):
        b = ctypes.create_string_buffer(n); got = ctypes.c_size_t()
        if not k32.ReadProcessMemory(h, a, b, n, ctypes.byref(got)):
            raise IOError(hex(a))
        return b.raw

    def fstr(a):
        p, n = struct.unpack("<Qi", rd(a, 12))
        if not p or n <= 0 or n > 256:
            return None
        return rd(p, n * 2).decode("utf-16le", "replace").rstrip("\x00")

    obj = int(sys.argv[1], 16)
    m = obj + MAP_OFFSET
    data, num, mx = struct.unpack("<Qii", rd(m, 16))
    out = {}
    for k in range(mx):
        try:
            key, val = fstr(data + k * STRIDE), fstr(data + k * STRIDE + 16)
        except IOError:
            continue
        if key and val and len(key) <= 4 and val.startswith("card_"):
            out[key] = val
    path = sys.argv[2] if len(sys.argv) > 2 else "deck_codes.json"
    with open(path, "w", encoding="utf-8") as fp:
        json.dump(dict(sorted(out.items())), fp, ensure_ascii=False, indent=0)
    print("map num=%d max=%d, wrote %d codes -> %s" % (num, mx, len(out), path))


if __name__ == "__main__":
    main()
