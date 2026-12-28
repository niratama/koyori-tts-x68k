# koyori-tts-x68k

超軽量日本語ニューラル音声合成モデル **[Koyori-TTS Pico](https://koyori.yosbase.dev/pico/)（996 バイト）** を、**SHARP X68000（Human68k / MC68000 / OKI MSM6258V ADPCM）** 向けに移植した非公式ポートです。

計算方式は [ksasao/koyori-tts-pico-for-arduino](https://github.com/ksasao/koyori-tts-pico-for-arduino) および [ksasao/koyori-tts-pico-for-msx](https://github.com/ksasao/koyori-tts-pico-for-msx) をベースにしており、浮動小数点・`<math.h>`・`malloc` ゼロ、MC68000 アセンブリ（`macCol`）で高速化しています。

> [!NOTE]
> 非公式の移植版であり、Koyori-TTS の作者による公認および保証はありません。

## 特徴

- **極小バイナリ**: `koyori68k.x` 単体 **72.4 KB**（外部ファイル不要）
- **Shift-JIS / UTF-8 / ローマ字 入力対応**: Human68k のコマンドラインから Shift-JIS のひらがな・カタカナ、またはローマ字をそのまま入力して発声できます（`^` / `↓` でアクセント核、空白でアクセント句区切り）
- **OKI MSM6258V ADPCM 出力**:
  - `-15k`（デフォルト）：15.625 kHz（8 kHz 波形を中点補間で 2 倍アップサンプル）
  - `-7k`：7.8125 kHz（1:1 ネイティブ出力、省バッファ）

## X68000 (Human68k) での使い方

```text
C>koyori68k.x -help
C>koyori68k.x
C>koyori68k.x こんにちわ、こより ぴ^こです。
C>koyori68k.x "konnichiwa, koyori pi^ko desu."
C>koyori68k.x -7k おはよう ございま^す。
```

| オプション | 説明 |
|---|---|
| `-15k` | 15.625 kHz ADPCM 出力（2倍中点補間、デフォルト） |
| `-7k` | 7.8125 kHz ADPCM 出力（1:1 出力、バッファ半分） |
| `-help` | ヘルプ表示 |

## ビルド方法（Windows / PowerShell）

[elf2x68k](https://github.com/yunkya2/elf2x68k) ツールチェイン（`toolchains/m68k-xelf/` または隣接する `../kome-tts-retro/toolchains/m68k-xelf/`）を使用してビルドします。

```powershell
.\build_x68k.ps1
```

## ライセンス

本リポジトリは [LICENSE.md](LICENSE.md) に従います：

- **コード**: Apache License 2.0（[licenses/LICENSE](licenses/LICENSE), [NOTICE](NOTICE)）
- **音声モデル・`koyori_tables.h`・これらを含む実行ファイル**: [Koyori Model License 2.0](licenses/LICENSE-model.md) および [Koyori Voice Terms 1.0](licenses/speakers/koyori/NOTICE.md)
- **生成音声（話者 Koyori）**: [Koyori Voice Terms 1.0](licenses/speakers/koyori/NOTICE.md)

Voice by Koyori-TTS (Koyori)
