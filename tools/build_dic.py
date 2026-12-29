#!/usr/bin/env python3
"""
Build MC68000 big-endian external Shift-JIS G2P dictionary (DIC.DAT)
from SudachiDict small_lex.zip (Apache License 2.0).

Format (all multi-byte integers are Big-Endian for native MC68000 access):
  Header (20 bytes):
    char     magic[4]    = "KDIC"
    uint32_t n_words     (number of multi-char kanji words, sorted by SJIS bytes)
    uint32_t n_kanji     (number of single kanji entries, sorted by uint16 SJIS)
    uint32_t word_pool_sz
    uint32_t kanji_pool_sz
  uint32_t first_idx[257]    (bucket index into word_offs by first SJIS byte)
  uint32_t word_offs[n_words] (byte offset into word_pool)
  uint8_t  word_pool[word_pool_sz]:
    each record: [u8 key_len][key_len SJIS bytes][u8 read_len][read_len kana_ids]
  KanjiEntry[n_kanji] (6 bytes each: u16 sjis, u32 read_off into kanji_pool):
    wait - kanji_pool_sz < 65536 so u16 read_off -> 4 bytes each!
  uint8_t  kanji_pool[kanji_pool_sz]:
    each record: [u8 read_len][read_len kana_ids]

Kana ID encoding:
  1..90  -> U+30A1..U+30FA (ァ..ヺ)
  91     -> U+30FC (ー)
"""
import csv
import io
import os
import struct
import sys
import zipfile

DEFAULT_NOUNS = 4500
DEFAULT_VERBS = 2500

# Colloquial reading overrides where SudachiDict's lowest-cost entry is formal/archaic
OVERRIDES = {
    "明日": "アシタ",
    "今日": "キョウ",
    "昨日": "キノウ",
    "今年": "コトシ",
    "日本": "ニホン",
    "一人": "ヒトリ",
    "二人": "フタリ",
    "何": "ナニ",
    "私": "ワタシ",
    "彼": "カレ",
    "彼女": "カノジョ",
    "仕事納め": "シゴトオサメ",
    "仕事始め": "シゴトハジメ",
    "年末年始": "ネンマツネンシ",
    "大晦日": "オオミソカ",
    "正月": "ショウガツ",
    "拾っ": "ヒロッ",
    "拾う": "ヒロウ",
    "拾い": "ヒロイ",
    "納め": "オサメ",
    "飲み会": "ノミカイ",
    "楽しみ": "タノシミ",
}


def is_kanji(ch):
    cp = ord(ch)
    return (0x4E00 <= cp <= 0x9FFF) or cp == 0x3005


def has_kanji(s):
    return any(is_kanji(c) for c in s)


def encode_kana(reading):
    out = bytearray()
    for ch in reading:
        cp = ord(ch)
        if 0x3041 <= cp <= 0x3096:
            cp += 0x60
        if 0x30A1 <= cp <= 0x30FA:
            out.append(cp - 0x30A0)
        elif cp == 0x30FC:
            out.append(91)
        else:
            return None
    if not out or len(out) > 30:
        return None
    return bytes(out)


def main():
    if len(sys.argv) < 2:
        print("Usage: python tools/build_dic.py <path/to/small_lex.zip> [out_path] [--full|--large|--mega]")
        sys.exit(1)
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    is_mega  = "--mega"  in sys.argv[1:]
    is_large = "--large" in sys.argv[1:]
    is_full  = "--full"  in sys.argv[1:]
    zip_path = args[0]
    out_path = args[1] if len(args) > 1 else "DIC.DAT"
    if is_mega:
        max_nouns, max_verbs = 999999, 999999
    elif is_large:
        max_nouns, max_verbs = 38000, 26000
    elif is_full:
        max_nouns, max_verbs = 12000, 10000
    else:
        max_nouns, max_verbs = DEFAULT_NOUNS, DEFAULT_VERBS

    nouns = {}   # surface -> (cost, kana_bytes)
    verbs = {}   # surface -> (cost, kana_bytes)
    kanjis = {}  # single kanji -> (cost, kana_bytes)

    with zipfile.ZipFile(zip_path) as zf:
        csv_name = zf.namelist()[0]
        with io.TextIOWrapper(zf.open(csv_name), encoding="utf-8") as f:
            reader = csv.reader(f)
            for row in reader:
                if len(row) < 12:
                    continue
                # Skip Sudachi non-standalone A-unit / bound rendaku entries (left_id == -1)
                if row[1] == "-1" or row[2] == "-1":
                    continue
                surf = row[0]
                if not surf or not has_kanji(surf) or len(surf) > 6:
                    continue
                # Must start with kanji (so longest-match triggers cleanly on kanji!)
                if not is_kanji(surf[0]):
                    continue
                # Skip symbols
                pos1 = row[5]
                if pos1 in ("補助記号", "記号", "空白"):
                    continue
                try:
                    sjis = surf.encode("cp932")
                except UnicodeEncodeError:
                    continue
                if len(sjis) > 12:
                    continue
                kb = encode_kana(row[11])
                if kb is None:
                    continue
                cost = int(row[3])
                if row[6] == "固有名詞":
                    cost += 1500
                if len(surf) == 1:
                    if surf not in kanjis or cost < kanjis[surf][0]:
                        kanjis[surf] = (cost, kb)
                elif pos1 in ("動詞", "形容詞", "形状詞"):
                    v_cost = cost - (2000 if len(surf) == 2 else 0)
                    if surf not in verbs or v_cost < verbs[surf][0]:
                        verbs[surf] = (v_cost, kb)
                else:
                    if surf not in nouns or cost < nouns[surf][0]:
                        nouns[surf] = (cost, kb)

    # Apply colloquial overrides
    for surf, rd in OVERRIDES.items():
        kb = encode_kana(rd)
        if len(surf) == 1:
            kanjis[surf] = (-10000, kb)
        else:
            nouns[surf] = (-10000, kb)

    # Balanced selection: top max_nouns + top max_verbs (deduplicated by lowest cost)
    merged = {}
    for surf, val in sorted(nouns.items(), key=lambda kv: kv[1][0])[:max_nouns]:
        merged[surf] = val
    for surf, val in sorted(verbs.items(), key=lambda kv: kv[1][0])[:max_verbs]:
        if surf not in merged or val[0] < merged[surf][0]:
            merged[surf] = val
    word_list = [(surf.encode("cp932"), kb) for surf, (_, kb) in merged.items()]
    word_list.sort(key=lambda kv: kv[0])

    kanji_list = []
    for ch, (_, kb) in kanjis.items():
        sb = ch.encode("cp932")
        if len(sb) == 2:
            code = (sb[0] << 8) | sb[1]
            kanji_list.append((code, kb))
    kanji_list.sort(key=lambda kv: kv[0])

    # Build word_pool + word_offs + first_idx[257]
    word_pool = bytearray()
    word_offs = []
    first_idx = [0] * 257
    for idx, (sjis, kb) in enumerate(word_list):
        word_offs.append(len(word_pool))
        word_pool.append(len(sjis))
        word_pool.extend(sjis)
        word_pool.append(len(kb))
        word_pool.extend(kb)
        first_idx[sjis[0] + 1] += 1
    for b in range(1, 257):
        first_idx[b] += first_idx[b - 1]

    # Build kanji_pool + kanji_entries (4 bytes each: u16 sjis, u16 read_off)
    kanji_pool = bytearray()
    kanji_entries = bytearray()
    for code, kb in kanji_list:
        off = len(kanji_pool)
        assert off < 65536, f"kanji_pool overflow: {off}"
        kanji_entries.extend(struct.pack(">HH", code, off))
        kanji_pool.append(len(kb))
        kanji_pool.extend(kb)

    header = struct.pack(
        ">4sIIII",
        b"KDIC",
        len(word_list),
        len(kanji_list),
        len(word_pool),
        len(kanji_pool),
    )

    with open(out_path, "wb") as f:
        f.write(header)
        for v in first_idx:
            f.write(struct.pack(">I", v))
        for v in word_offs:
            f.write(struct.pack(">I", v))
        f.write(word_pool)
        f.write(kanji_entries)
        f.write(kanji_pool)

    total = os.path.getsize(out_path)
    print(f"Wrote {out_path}: {total} bytes ({total/1024:.2f} KB)")
    print(f"  words={len(word_list)} (pool={len(word_pool)} B), kanji={len(kanji_list)} (pool={len(kanji_pool)} B)")


if __name__ == "__main__":
    main()
