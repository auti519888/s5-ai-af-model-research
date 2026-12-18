#!/usr/bin/env python3
"""verify_upd.py — 松下 MC801 UPD 容器自检工具（不含任何加解密实现）

用途
    1. 校验你自己构建/修改过的 UPD 容器结构是否完整：外层头、外层 CRC32、
       内层组件表、保留区零填充。
    2. 给出 --base 时，逐组件比对两个容器的密文片段，报告哪些分区被改动过。
       因为 AES-CBC 同明文必得同密文，密文相同即明文相同，不需要解密。

用法
    python3 verify_upd.py MC801.upd
    python3 verify_upd.py my_build.bin --base official.bin

退出码
    0 = 全部检查通过
    1 = 有 FAIL
    2 = 参数/读文件错误

注意
    本工具只证明“容器没写坏”，不证明“内容安全”。是否该改某个分区，
    请对照 docs/01-container-and-partitions.md 里的硬红线说明自行判断。
"""

from __future__ import annotations

import sys
import zlib
from pathlib import Path

# ---- 容器结构常量（MC801 / 固件 2.9~3.0 通用）----
HDR_SIZE = 0x200          # 头部区长度，也是数据区起始
HDR_DUP = 0x2A0           # 头部在 0x2A0 处的副本，实机 0x068C702E 会比对
INNER_HDR = 0x2E0         # 内层表头：first_rel / total_len / count
TABLE_BASE = 0x2EC        # 组件表起点
ENTRY_SIZE = 0x5C         # 每个组件表项 92 字节
CRC_FIELD = 0x40          # 外层 CRC32 存放位置
U_TYPE_OFF = 0x20
CRC_ALG_OFF = 0x2C
ENC_ALG_OFF = 0x34
DATA_OFF_OFF = 0x38
PAYLOAD_LEN_OFF = 0x3C
EXPECT_U_TYPE = 0x00010004

failures: list[str] = []


def ok(msg: str) -> None:
    print(f"  [PASS] {msg}")


def fail(msg: str) -> None:
    failures.append(msg)
    print(f"  [FAIL] {msg}")


def info(msg: str) -> None:
    print(f"  [INFO] {msg}")


def u32(b: bytes, off: int) -> int:
    return int.from_bytes(b[off:off + 4], "little")


def parse_entries(raw: bytes, count: int) -> list[dict]:
    out = []
    for i in range(count):
        o = TABLE_BASE + i * ENTRY_SIZE
        out.append({
            "idx": i,
            "name": raw[o:o + 12].rstrip(b"\x00").decode("ascii", "replace"),
            "rel_off": u32(raw, o + 0x0C),
            "size": u32(raw, o + 0x10),
            "flash_addr": u32(raw, o + 0x14),
            "enc": u32(raw, o + 0x18),
            "sha256_hex": raw[o + 0x1C:o + 0x3C].hex(),
        })
    return out


def check(path: Path, base: Path | None) -> None:
    raw = path.read_bytes()
    print(f"\n文件: {path}")
    print(f"大小: {len(raw):,} B")

    if len(raw) < HDR_SIZE:
        fail("文件短于 0x200，不是 UPD 容器")
        return

    # --- 结构字段 ---
    hdr_sz = u32(raw, 0x04)
    fmt_ver = u32(raw, 0x08)
    if hdr_sz != HDR_SIZE:
        fail(f"头部长度 0x{hdr_sz:X}（应为 0x{HDR_SIZE:X}）")
    else:
        ok(f"头部长度 0x{hdr_sz:X}")
    if fmt_ver != HDR_SIZE:
        fail(f"格式版本 0x{fmt_ver:X}（应为 0x{HDR_SIZE:X}）")
    else:
        ok(f"格式版本 0x{fmt_ver:X}")

    if b"MC801" in raw[:0x40]:
        ok("机型标识 MC801 存在")
    else:
        fail("头部前 0x40 字节找不到机型标识 MC801")

    u_type = u32(raw, U_TYPE_OFF)
    if u_type != EXPECT_U_TYPE:
        fail(f"u_type=0x{u_type:08X}（应为 0x{EXPECT_U_TYPE:08X}：保活生效且非整片擦除）")
    else:
        ok(f"u_type=0x{u_type:08X}（校准保活、bit17 整片擦除=0）")

    if raw[:0x40] != raw[HDR_DUP:HDR_DUP + 0x40]:
        fail("外层头 0x000..0x040 与副本 0x2A0..0x2E0 不一致（相机将拒绝）")
    else:
        ok("头部与 0x2A0 处副本一致")

    crc_alg = u32(raw, CRC_ALG_OFF)
    enc_alg = u32(raw, ENC_ALG_OFF)
    data_off = u32(raw, DATA_OFF_OFF)
    payload_len = u32(raw, PAYLOAD_LEN_OFF)
    if crc_alg != 3 or enc_alg != 3:
        fail(f"crc_alg={crc_alg}, enc_alg={enc_alg}（都应为 3）")
    else:
        ok("crc_alg=3, enc_alg=3")

    if data_off != HDR_SIZE:
        fail(f"data_off=0x{data_off:X}（应为 0x{HDR_SIZE:X}）")
    if data_off + payload_len != len(raw):
        fail(f"data_off+payload_len=0x{data_off + payload_len:X} 与文件大小 0x{len(raw):X} 不符")
    elif data_off == HDR_SIZE:
        ok(f"payload_len=0x{payload_len:X}，与文件大小吻合")

    # --- 外层 CRC32 ---
    if data_off < len(raw):
        stored = u32(raw, CRC_FIELD)
        calc = zlib.crc32(raw[data_off:]) & 0xFFFFFFFF
        if stored != calc:
            fail(f"外层 CRC32 不符：头部=0x{stored:08X}，实算=0x{calc:08X}（改完内容必须重算）")
        else:
            ok(f"外层 CRC32 通过 (0x{calc:08X})")

    # --- 保留区 ---
    if any(raw[0x44:HDR_SIZE]):
        fail("0x044..0x1FF 保留区非零（该区不受 CRC 保护，必须留零）")
    else:
        ok("0x044..0x1FF 保留区全零")

    # --- 内层表头 ---
    first_rel = u32(raw, INNER_HDR)
    total_len = u32(raw, INNER_HDR + 4)
    count = u32(raw, INNER_HDR + 8)
    info(f"内层表头 first_rel=0x{first_rel:X}, total=0x{total_len:X}, count={count}")
    if count != 48:
        fail(f"组件数 {count}（应为 48）")
    if any(raw[TABLE_BASE + count * ENTRY_SIZE:HDR_SIZE * 11]):
        fail("组件表尾部填充区非零")

    if count != 48 or TABLE_BASE + count * ENTRY_SIZE > len(raw):
        return

    entries = parse_entries(raw, count)

    # 偏移不得重叠、不得越界
    ends = []
    for e in entries:
        start = data_off + e["rel_off"]
        if e["size"] and start + e["size"] > len(raw):
            fail(f"[{e['idx']:2d}] {e['name']} 越界：0x{start:X}+0x{e['size']:X}")
        ends.append((e["rel_off"], e["rel_off"] + e["size"], e["idx"], e["name"]))
    ends.sort()
    for prev, cur in zip(ends, ends[1:]):
        if prev[1] > cur[0]:
            fail(f"分区重叠：[{prev[2]}] {prev[3]} 与 [{cur[2]}] {cur[3]}")
    ok("48 个组件偏移无重叠、无越界")

    print(f"\n  组件表（{count} 项）")
    print(f"  {'idx':>3}  {'name':<12} {'rel_off':>10} {'size':>10} {'flash_addr':>10} enc")
    for e in entries:
        print(f"  {e['idx']:>3}  {e['name']:<12} 0x{e['rel_off']:08X} "
              f"{e['size']:>10,} 0x{e['flash_addr']:08X} {e['enc']}")

    # --- 与基准逐分区比对（纯密文比对，无需解密）---
    if base is None:
        info("未提供 --base，跳过“哪些分区被改动”的比对")
        return

    base_raw = base.read_bytes()
    if len(base_raw) != len(raw):
        fail(f"基准容器大小不同（{len(base_raw):,} vs {len(raw):,}），不是同一版固件")
        return

    print(f"\n与基准逐分区比对: {base}")
    changed = []
    for e in entries:
        a = data_off + e["rel_off"]
        b = a + e["size"]
        if raw[a:b] != base_raw[a:b]:
            changed.append(e)
            print(f"  [DIFF] [{e['idx']:2d}] {e['name']:<12} 0x{e['rel_off']:08X} 已改动")
    if not changed:
        info("48 个分区与基准逐字节完全相同")
    else:
        info(f"改动分区 {len(changed)} 个: " +
             ", ".join(f"[{e['idx']}]{e['name']}" for e in changed))
        info("确认这些改动都是你有意为之；尤其是加密标志 enc 与分区写入地址不可变")


def main() -> int:
    args = [a for a in sys.argv[1:]]
    if not args or args[0] in ("-h", "--help"):
        print(__doc__)
        return 2
    path = Path(args[0])
    base = None
    if "--base" in args:
        i = args.index("--base")
        if i + 1 >= len(args):
            print("--base 需要跟一个基准容器路径")
            return 2
        base = Path(args[i + 1])
    for p in (path, base):
        if p is not None and not p.is_file():
            print(f"读不到文件: {p}")
            return 2

    print("=" * 66)
    print("  MC801 UPD 容器自检")
    print("=" * 66)
    check(path, base)
    print("\n" + "=" * 66)
    if failures:
        print(f"  结论: 有 {len(failures)} 项 FAIL —— 不要刷")
        for f in failures:
            print(f"   × {f}")
        print("=" * 66)
        return 1
    print("  结论: 结构检查全部通过（还需自行确认改动分区是否合法）")
    print("=" * 66)
    return 0


if __name__ == "__main__":
    sys.exit(main())
