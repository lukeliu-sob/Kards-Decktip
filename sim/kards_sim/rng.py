"""UE FRandomStream 复刻（Engine/Core Math/RandomStream.h）。种子是隐藏信息，只用于离线重放。"""
import struct

M32 = 0xFFFFFFFF


def to_i32(v):
    v &= M32
    return v - (1 << 32) if v & 0x80000000 else v


class RandomStream:
    """与 UE 的 FRandomStream 相同：Seed = Seed * 196314165 + 907633515（mod 2^32）"""
    __slots__ = ("initial_seed", "seed", "draws")

    def __init__(self, seed=0):
        self.initial_seed = to_i32(seed)
        self.seed = to_i32(seed)
        self.draws = 0                      # 本模拟器里取过几次（调试用）

    def mutate(self):
        self.seed = to_i32((self.seed & M32) * 196314165 + 907633515)
        self.draws += 1

    def fraction(self):
        self.mutate()
        f = struct.unpack("<f", struct.pack("<I", 0x3F800000 | ((self.seed & M32) >> 9)))[0]
        return f - 1.0

    def rand_helper(self, a):
        # UE5: A > 0 ? Min(TruncToInt(GetFraction() * float(A)), A - 1) : 0（float 乘法，按单精度舍入）
        if a <= 0:
            return 0
        prod = struct.unpack("<f", struct.pack("<f", self.fraction() * float(a)))[0]
        return min(int(prod), a - 1)

    def rand_range(self, lo, hi):
        return lo + self.rand_helper(hi - lo + 1)

    def copy(self):
        r = RandomStream(self.initial_seed); r.seed = self.seed; r.draws = self.draws
        return r

    def __repr__(self):
        return "RandomStream(init=%d, seed=%d, draws=%d)" % (self.initial_seed, self.seed, self.draws)


def steps_between(init, seed, cap=5_000_000):
    """从 InitialSeed 走到 Seed 要几步（找不到返回 None）"""
    s = init & M32; seed &= M32
    for n in range(cap):
        if s == seed:
            return n
        s = (s * 196314165 + 907633515) & M32
    return None
