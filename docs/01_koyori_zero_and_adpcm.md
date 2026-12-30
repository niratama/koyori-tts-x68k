# 第1回：X68000 で動く日本語音声合成の全体設計と ADPCM エンジン

[koyori-tts-x68k](https://github.com/niratama/koyori-tts-x68k) は、SHARP X68000（Human68k）上で漢字かな混じりの日本語テキストを読み上げ、さらに歌わせるコマンドラインツールです。10 MHz の MC68000（浮動小数点コプロセッサなし）で実用的に動かすため、音声合成エンジンから辞書検索、ADPCM 出力、FM 音源制御までをすべて整数演算とルックアップテーブルで実装しています。

本シリーズは全 4 回に分けて、その内部構造を解説します。

- 第1回（本記事）：全体構成、Koyori-TTS Pico / Zero エンジン、OKI ADPCM ソフトウェアエンコードと DMA 再生
- 第2回：[Shift-JIS 日本語 G2P と RAM 3 KB で動く SudachiDict 圧縮辞書](./02_sjis_g2p_and_sudachi_dic.md)
- 第3回：[YM2151 (OPM) リアルタイム FM 音声合成と歌唱エンジン](./03_ym2151_fm_and_singing.md)
- 第4回：[AI エージェントが X68000 の音を聴きながらチューニングする開発環境](./04_ai_audio_tuning_workflow.md)

---

## 全体アーキテクチャ

`koyori68k.x` は、入力された日本語テキスト（Shift-JIS / UTF-8 / ローマ字）を音素列へ変換し、指定されたモードに応じて 3 つの合成経路のいずれかへ渡します。

```mermaid
flowchart LR
    In["入力テキスト / 歌唱スコア"] --> G2P["日本語 G2P<br/>(オンディスク辞書 DIC.DAT)"]
    G2P --> Pico["Koyori-TTS Pico<br/>(4-bit RNN / 8 kHz OLA)"]
    G2P --> Zero["Koyori-TTS Zero<br/>(決定木 / 16 kHz OLA)"]
    Pico --> ADPCM["OKI MSM6258V ADPCM エンコーダ<br/>(IOCS DMA 再生 / WAV・PCM 保存)"]
    Zero --> ADPCM
    Zero -->|"100 Hz パラメータ"| OPM["YM2151 (OPM) FM 合成<br/>(-fm 読み上げ / -sing 歌唱)"]
```

すべての経路に共通する設計方針は 3 つです。

1. 浮動小数点演算（`<math.h>` を含む）を一切使わない
2. 動的メモリ確保（`malloc`）を原則使わず、固定サイズの静的バッファで完結させる
3. 10 MHz の MC68000 でボトルネックになる乗算命令と IOCS 呼び出しを減らす

---

## Koyori-TTS Pico と MC68000 向け乗算テーブル化

初期の実装で採用した Koyori-TTS Pico（`src/koyori_x68k.c`）は、996 バイトの 4-bit 量子化 RNN と 8 kHz パルス重畳加算（OLA）で構成される超軽量エンジンです。

MC68000 の符号付き乗算命令 `MULS.W` は最大 70 クロックかかるため、RNN の行列積でそのまま使うと生成時間が長くなります。Pico の重みは 4-bit（`-8` 〜 `+7`）の 16 通りしかありません。そこで起動時に 32 KB のルックアップテーブル `MUL_4B[1024][16]` を展開し、乗算をテーブル参照へ置き換えています。

```c
/* Precompute MUL_4B[x + 512][w + 8] = (int16_t)(x * w) */
for (x = -512; x < 512; x++) {
    int16_t *row = MUL_4B[x + 512];
    for (w = -8; w < 8; w++) row[w + 8] = (int16_t)(x * w);
}
```

さらに重み行列（`WW`・`WR`・`WO`）は、あらかじめ `((w + 8) << 1)` のバイトオフセット形式で `[6x16]` のブロックへ詰め替えています。これにより、MC68000 のデータレジスタに 6 要素分のアキュムレータを常駐させたまま行列積を回せるようになります。

---

## Koyori-TTS Zero への移行

現在の標準エンジンである Koyori-TTS Zero（`src/koyori_zero.h`）は、ニューラルネットワークを使わず決定木と 16 kHz OLA で音声を合成します。

Zero の特徴は計算量の軽さとパラメータの透明性です。前後の音素とアクセント情報から決定木のリーフを引き、有声スペクトル・無声スペクトル・ゲインを直接得られます。RNN の行列積が不要になるため、10 MHz MC68000 でも長文を高速に合成できます。出力波形の加算処理では MC68000 のインラインアセンブラ（`add.w` と `bvc.s`）で飽和加算 `z_sat_add` を実装し、オーバーフロー判定の分岐コストを抑えています。

```c
static inline int16_t z_sat_add(int16_t a, int16_t b) {
    int16_t r = a;
    __asm__ volatile (
        "add.w %1, %0\n\t"
        "bvc.s 1f\n\t"
        "bmi.s 2f\n\t"
        "move.w #-32768, %0\n\t"
        "bra.s 1f\n\t"
        "2: move.w #32767, %0\n\t"
        "1:"
        : "+d"(r) : "d"(b) : "cc"
    );
    return r;
}
```

さらに Zero の決定木リーフが持つフォルマント情報と有声・無声ゲインは、第 3 回で解説する YM2151 (OPM) への直接変換（`-fm` / `-sing`）にもそのまま活用できました。

---

## OKI MSM6258V ADPCM ソフトウェアエンコードと DMA 再生

X68000 が標準搭載する PCM 音源は OKI MSM6258V（4-bit ADPCM、最大 15.625 kHz）です。`koyori68k.x` は、生成した 12-bit 符号付き PCM サンプル（`-2048` 〜 `+2047`）を即座に MSM6258V 互換の 4-bit ADPCM ニブルへ変換します。

エンコーダは 49 段階のステップテーブル `ADPCM_STEP[49]` とインデックス差分テーブル `ADPCM_DIFF[8]` を使い、シフトと加減算だけで 1 サンプルを処理するマクロ `ADPCM_ENCODE_NIBBLE12` としてインライン展開しています。

再生には Human68k の IOCS を使い、通常再生とストリーミング再生の 2 方式を用意しています。通常再生では ADPCM バッファ（最大 128 KB）へエンコードしたあと IOCS で一括 DMA 再生します。長文向けのストリーミング再生（`-stream`）では IOCS の Linked-Array-Chain DMA（`_iocs_adpcmlot`）を使い、チャンク単位で生成と再生を並行させて発声開始までの遅延を減らします。また、ファイル出力（`-o` / `-wav` / `-adpcm`）と無音保存（`-silence`）にも対応しており、再生せずに PC 側へ持ち帰る用途にも使えます。

---

次回の [第2回](./02_sjis_g2p_and_sudachi_dic.md) では、この音声合成エンジンの前段にあたる Shift-JIS 日本語 G2P と、RAM わずか 3 KB で最大 35 万語の辞書を引けるオンディスク二分探索の設計を解説します。
