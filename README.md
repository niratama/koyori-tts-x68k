# koyori-tts-x68k

超軽量日本語音声合成モデル **[Koyori-TTS Pico](https://koyori.yosbase.dev/pico/)（996 B ニューラルモデル）** および **[Koyori-TTS Zero](https://github.com/yossy79/Koyori-TTS-Zero)（NN 推論 0 回・ネイティブ 16 kHz 決定木エンジン）** を、**SHARP X68000（Human68k / MC68000 / OKI MSM6258V ADPCM）** 向けに移植・極限最適化した非公式ポートです。

計算方式は [ksasao/koyori-tts-pico-for-arduino](https://github.com/ksasao/koyori-tts-pico-for-arduino) および [ksasao/koyori-tts-pico-for-msx](https://github.com/ksasao/koyori-tts-pico-for-msx) をベースにしており、**浮動小数点・`<math.h>`・`malloc` ゼロ**の純 C ＋ **フル MC68000 アセンブリ**で実装しています。

> [!NOTE]
> 非公式の移植版であり、Koyori-TTS の作者による公認および保証はありません。

## 特徴

- **初代 X68000（10 MHz）から 25 MHz まで全機種でリアルタイム・ストリーミング発声**: ハードウェア・リンクアレイチェイン DMA（`_iocs_adpcmlot`）により、漢字かな混じり文でも途切れなく喋り続けます（`Underruns: 0`）。
  - **10 MHz（初代 X68000 実機相当）**: **`-zero -7k -stream`**（8 kHz ネイティブ Zero エンジン）で **RTF 0.85×・開始遅延 0.16 秒・全 5 文 `Underruns: 0`** で完全リアルタイム達成！
  - **16 MHz（X68000 XVI 実機相当）**: **`-zero -stream`**（15.625 kHz フルネイティブ）で **RTF 0.84×・開始 0.10 秒**、`-zero -7k` で **RTF 0.51×・開始 0.06 秒**（Pico `-half` でも 7.8k/15.6k ともにリアルタイム）
  - **25 MHz（X68000 Z / XVI OC）**: **`-zero -stream`** で **RTF 0.56×・開始 0.07 秒**、`-zero -7k` で **RTF 0.33×・開始 0.04 秒**（Pico 無劣化 `-15k` でも **RTF 0.84×**）
- **純 YM2151 (OPM) FM 音源リアルタイム音声合成モード（`-fm` / `-opm`）**: **ADPCM 不使用・波形合成ゼロ・CPU 負荷 5% 未満**で、X68000 内蔵 YM2151（4.000 MHz）の 7ch のみでリアルタイム日本語発声！
  - Ch 0–1（`ALG 4`）：偶数/奇数倍音クロスフェードによるクリックレス F1 / F2 ＋ プロトタイプ別動的帯域幅（Q 制御）
  - Ch 2（`ALG 4`）：動的帯域幅付き F3、Ch 3（`ALG 7`）：F0 基音補強、Ch 4（`ALG 4`, +1oct / `MUL=0`）：最大 30×F0（約 3.5〜5.6 kHz）の F4
  - Ch 5（`ALG 4, FB=7`）：有声摩擦音（ザ行・ジャ行）専用ピッチ同期バズ、Ch 7（`ALG 7`）：YM2151 ハードウェアノイズ（反比例ノイズクロックマッピング＋2 ms × 5 サブステップ破裂音ピークホールド）
- **YM2151 (OPM) リアルタイム歌唱モード（`-sing` / `-singfile`）**: **ADPCM 不使用・YM2151 8ch フル活用**で、Koyori Zero のフォルマントを音階・ポルタメント・ビブラート・強弱付きでリアルタイム歌唱！
  - **Ch 6 1ch 4 声同時和音＆4 音色伴奏**：`ALG 7`（4 オペレータ並列）＋倍音比 `MUL` により、たった 1 チャンネルから純正律 4 声和音（メジャー／マイナー／7th／sus4／5th）を同時発音（単音は `epiano` / `koto` / `bass` / `bell`）
  - **ADPCM オケ同時再生（`-bgm`）**：空き ADPCM チャンネルのリンクアレイチェイン DMA で最大 3 MB の生 OKI ADPCM 伴奏と完全同期（端数繰り越しタイマーでドリフトゼロ）
  - **リアルタイム 3 色カラオケ字幕＆GVRAM 動画同時再生（`-video` / `KVID`）**：Human68k 標準 4 色テキストでタイトル／間奏を水色（`!` 行）、歌い進める歌詞を白→黄色へリアルタイム色ワイプ（`>` 行）。`-video <file.kvd>` 指定時は 16 色 / 256 色 GVRAM 動画（68k ASM 差分 RLE、256×256 全幅自動切替）を同時再生し、TVRAM プレーン 2 で「文字の後ろだけ黒バック」のカラオケ MV 字幕をハードウェア合成（`tools/encode_kvid.py` 同梱）
- **極小デュアルエンジン・バイナリ**: `koyori68k.x` 単体 **203.0 KB**（Zero デフォルト ＋ YM2151 FM 発声＆歌唱 ＋ 男性声/フォルマント変換 ＋ KVID 動画再生 ＋ Pico 切替 ＋ `awa-g2p` 1,200 漢字辞書内蔵、単体動作可能）
- **オンディスク外部拡張辞書（RAM 消費 3 KB 固定）**: SudachiDict（Apache-2.0）由来の MC68000 ビッグエンディアン辞書を **3 KB 静的キャッシュ＋オンディスク二分探索（`fseek`/`fread`）** で検索。用途に応じて 4 サイズから選択可能（`tools/build_dic.py` で生成可能）：
  - `DIC.DAT`（121 KB / 6,928 語＋3,691 単漢字）：省容量 FDD 向け（標準同梱）
  - `DIC_FULL.DAT`（324 KB / 21,877 語＋3,691 単漢字）：バランス版（標準同梱）
  - `DIC_LARGE.DAT`（959 KB / 63,538 語＋3,691 単漢字）：2HD FDD 1 枚（1.2 MB）最大構成（Releases 別配布）
  - `DIC_MEGA.DAT`（6.05 MB / 351,977 語＋3,691 単漢字）：HDD / WinDrv / エミュレータ向け全収録版（Releases 別配布）
- **Shift-JIS 漢字・かな・英数フル対応（`awa-g2p` デフォルト）**: すべてのテキスト入力（漢字・ひらがな・英数字・単位）をデフォルトで `awa-g2p`（25 MHz で 0.01 秒 / 10 MHz で 0.04 秒）によりアクセント付きかなへ変換して即発声。従来のかな＋`^`・ローマ字直接入力も `-raw` で使えます。
- **長文連続ストリーミング対応（最大 1024 DMA チャンク / 約 33.5 秒）**: 12.5 秒（784 フレーム）超の長文でも `Underruns: 0` で最後まで途切れず読み上げます。
- **MC68000 極限最適化**:
  - 32 KB 事前計算 `MUL_4B` LUT ＋ **6 並列レジスタ常駐 68k ASM 行列積**（`MULS.W` ゼロ、**22 クロック/MAC**）
  - 256B ミラー `LCOS` ＋キャリー分岐 `bcc` による **68k ASM 対数余弦変換**（`cosSum`）
  - 事前ミラー展開＋4 倍アンロール **68k ASM 重畳加算**（`overlapAdd`）
  - 全状態レジスタ常駐 **68k ASM OKI ADPCM エンコーダ**（`-7k`）

---

## X68000 (Human68k) での使い方

ビルド済みバイナリは `bin/`（最新版 `bin/koyori68k_1.15.3.x`・`bin/koyorid_1.15.3.x` ＋ 外部辞書 `bin/DIC.DAT`・`bin/DIC_FULL.DAT` ＋ サンプル曲 `songs/`）または [GitHub Releases](https://github.com/niratama/koyori-tts-x68k/releases)（`DIC_LARGE.DAT`・`DIC_MEGA.DAT` 含む）から入手できます。

```text
C>koyori68k.x -help
C>koyori68k.x -sing sakura
C>koyori68k.x -sing chocho
C>koyori68k.x -singfile songs\sakura.txt
C>koyori68k.x -singfile songs\hotaru.txt
C>koyori68k.x -fm 明日は仕事納めです。
C>koyori68k.x -fm -male 明日は仕事納めです。
C>koyori68k.x -fm -dicfile DIC_MEGA.DAT -v 午前十時、彼女は新宿のジャズ喫茶にいた。
C>koyori68k.x -7k -stream 明日は仕事納めです。
C>koyori68k.x -stream X68000は16MHzです。
C>koyori68k.x -pico -stream 橋の端で、箸を拾った。
C>koyori68k.x -half -stream 橋の端で、箸を拾った。
C>koyori68k.x -raw "konnichiwa, koyori ze^ro desu."
```

| オプション | 説明 |
|---|---|
| `-zero` | **Koyori-TTS Zero エンジン**を使用（**デフォルト**、`-z` も可、0-NN 決定木・10 MHz `-7k` / 16 MHz `-15k` でリアルタイム！） |
| `-fm` | **YM2151 (OPM) 純 FM 音源リアルタイム音声合成モード**（`-opm` も可、ADPCM 不使用・7ch 駆動・10 MHz で CPU 負荷 5% 未満！） |
| `-sing [arg]` | **YM2151 リアルタイム歌唱モード**（`sakura` / `chocho` 内蔵デモ、または `"t100 sa:a4:4 ku:a4:4 ra:b4:2"` 形式のスコア直接指定。Ch 6 で FM 伴奏同時演奏！） |
| `-singfile <path>` | スコアテキストファイルからリアルタイム歌唱（`-sf` も可、最大 16 KB、`songs/sakura.txt`, `songs/chocho.txt`, `songs/hotaru.txt`, `songs/saints.txt` 同梱） |
| `-male` | 男性声プリセット（フォルマント 80%＋胸声 F0 ブースト、`-fm` 読み上げ時はピッチ 55%） |
| `-formant <pct>` | フォルマント周波数倍率（`-fmt` も可、`50`〜`150`、既定 `100`。`80`＝男性、`120`＝高め/子ども声） |
| `-speed <pct>` | Zero / `-fm` / `koyorid.x` 発声の話速倍率（`-spd` も可、`50`〜`400`%、既定 `100`＝1.0×、`400`＝4.0×高速読み上げ） |
| `-bgm <path>` | `-sing` / `-singfile` 中に生 OKI ADPCM 伴奏ファイルを DMA 同時再生（デフォルト 15.625 kHz、`-7k` で 7.8125 kHz、Ch 6 は自動ミュート） |
| `-nobgm` | スコアファイル内の `bgm` / `delay` 指定を無視し、YM2151 単体（Ch 6 伴奏）で即再生 |
| `-video <path>` | KVID 16 色 / 256 色 GVRAM 動画を再生（`-vid` も可。`-sing` / `-singfile` と併用で同期再生＋黒バック付きカラオケ MV 表示、単独指定で動画単体ベンチマーク再生） |
| `-novideo` | スコアファイル内の `video` 指定を無効化（`-novid` も可） |
| `-laglog <path>` | `-video` 同時再生時の処理落ち（>20 ms）プロファイルをファイルへ保存（`-prof` も可） |
| `-delay <cs>` | `-bgm` 同期用の開始ウェイト（10 ms 単位、`-wait` も可。スコア内 `delay` を上書き） |
| `-ch6` / `-noch6` | YM2151 Ch 6 伴奏の強制 ON / OFF（`-accomp` / `-noaccomp` も可） |
| `-transpose <n>` | 歌唱と Ch 6 伴奏を一括で半音 `n` 移調（`-tr` も可、例：`-tr -2`, `-tr +3`） |
| `-pico` | **Koyori-TTS Pico エンジン**（996 B NN、16 ms フル）を使用（`-full` も可） |
| `-half` | **Pico 32 ms ハーフレート**モードへ自動切替（`-fast` も可、XVI 16 MHz でリアルタイム対応） |
| `-stream` | リンクアレイチェイン DMA（`_iocs_adpcmlot`）によるリアルタイム・ストリーミング再生（`-rt` も可、最大 1024 チャンク / 約 33.5 秒） |
| `-15k` | 15.625 kHz ADPCM 出力（デフォルト） |
| `-7k` | 7.8125 kHz ADPCM 出力（Zero は 8 kHz ネイティブ合成、10 MHz リアルタイム対応） |
| `-g2p` | `awa-g2p + DIC.DAT` を使用（**デフォルト**、漢字・ひらがな・英数すべて対応） |
| `-raw` | `awa-g2p` を無効化（従来のかな＋`^`・ローマ字直接入力、`-nog2p` も可） |
| `-dicfile <path>` | 外部辞書ファイルパスを指定（`-df` も可、デフォルト `DIC.DAT`、`DIC_FULL.DAT` / `DIC_LARGE.DAT` / `DIC_MEGA.DAT`） |
| `-o <path>` | 生成した生 OKI ADPCM データをファイルへ書き出し（`-out` も可） |
| `-silent` | ADPCM 再生をスキップ（`-silence`, `-noplay` も可。`-o` と併用でファイル保存のみ実行） |
| `-v` | G2P 変換後の読み（かな＋`^` アクセント）を合成前に Shift-JIS 表示（`-verbose`, `-show-g2p` も可） |
| `-help` | ヘルプ表示（`-h`, `--help`, `-?` も可） |

---

## 常駐キャラクタデバイスドライバ（`koyorid.x`）

`koyorid.x` は、Human68k の常駐キャラクタデバイス（既定デバイス名 `TTS`）として動作する **YM2151 Timer-B（10 ms 割り込み）駆動のバックグラウンド FM 音声合成ドライバ** です（ゼロ-libc / 常駐約 89 KB）。リダイレクトや `COPY` / `TYPE`、または CLI 引数でテキストを流すだけでプロンプトが即座に戻り、裏で YM2151 が発話します。

```text
C>koyorid.x                      (TTS デバイスとして常駐)
C>echo 明日は仕事納めです > TTS  (即座にプロンプトが戻り、裏で発話)
C>type speech.txt > TTS          (複数行テキストを連続読み上げ)
C>koyorid.x 午前十時、彼女は新宿のジャズ喫茶にいた。  (CLI 直接発話・DIC.DAT 自動適用)
C>koyorid.x -dicfile DIC_MEGA.DAT -v 午前十時、彼女は新宿のジャズ喫茶にいた。
C>koyorid.x -p -dicfile DIC_MEGA.DAT 午前十時、彼女は新宿のジャズ喫茶にいた。   (発話せず辞書変換テキストのみ出力)
C>koyorid.x -g2p -dicfile DIC_MEGA.DAT 午前十時、彼女は新宿のジャズ喫茶にいた。 (発話せず最終かな+^のみ出力)
C>koyorid.x -male 明日は仕事納めです   (男性声へ切替えて発話)
C>koyorid.x -female              (女性声へ戻す)
C>koyorid.x -stop                (再生中の発話を即時停止)
C>echo @male > TTS               (リダイレクトからのインライン制御も可: @male/@female/@fmt/@stop)
C>koyorid.x -s                   (常駐状態・キュー残量・Timer-B 動作確認)
C>koyorid.x -r                   (常駐解除・メモリ解放)
```

| オプション | 説明 |
|---|---|
| `-dev <name>` | 登録するキャラクタデバイス名を変更（最大 8 文字、既定 `TTS`。例：`-dev KOYORI`） |
| `-trap <0-7>` | 外部アプリ向け `TRAP` API の番号を変更（既定 `TRAP #6`、`ZMUSIC=#3`/`MXDRV=#4`/`PCM8=#2` と非競合） |
| `-notrap` | `TRAP` API の登録を無効化（キャラクタデバイスのみ常駐） |
| `-male` / `-female` | 声質切替（常駐時は初期値、常駐済みなら即時に声質変更。`-male` はフォルマント 80% / ピッチ 55%） |
| `-formant <pct>` | フォルマント倍率を指定（`-fmt` も可、`50`〜`150`、既定 `100`） |
| `-stop` | 再生中・キュー内の発話を即時停止（常駐済みクライアント実行時） |
| `-dicfile <path>` | CLI 直接発話時・`-p`/`-g2p` 時にクライアント側で適用する外部辞書を指定（`-df` も可、既定 `DIC.DAT`。常駐 RAM 増加 0 B） |
| `-nodic` | 外部辞書適用を無効化（内蔵 `awa-g2p` のみ使用） |
| `-p` | 発話せず、`SPEAK` に渡す辞書変換済み Shift-JIS テキストを標準出力へ出力（`-print` / `-dryrun` も可、未常駐でも動作） |
| `-g2p` | 発話せず、さらに `awa-g2p` で展開した最終ひらがな＋`^` アクセント文字列を標準出力へ出力（未常駐でも動作） |
| `-v` | CLI 直接発話時に辞書変換後の送信テキストを表示 |
| `-s` | 常駐状態・声質・キュー残フレーム数・発話数・Timer-B 割り込み回数を表示 |
| `-r` | 常駐ドライバを停止し、デバイスチェーンと `TRAP` ベクタを復元してメモリを解放（`-u` も可） |

#### 外部アプリ向け `TRAP` API（`src/koyorid_api.h` / `examples/koyorid_demo.s`）
常駐中の `koyorid.x` は既定で **`TRAP #6`**（ハンドラ直前 `-8` バイトにシグネチャ `"KOYORID\0"`）を公開します。
- **C 言語**：シングルヘッダ [src/koyorid_api.h](src/koyorid_api.h) を `#include` するだけで利用可能（サンプル：[examples/koyorid_demo.c](examples/koyorid_demo.c)）
- **MC68000 アセンブラ（`AS.X` / `HAS.X`）**：外部マクロファイル不要で単体アセンブル可能なフルアセンブラサンプル [examples/koyorid_demo.s](examples/koyorid_demo.s) を同梱（`HAS.X koyorid_demo.s` → `HLK.X koyorid_demo.o`）

| `d0.w` | 機能 | 引数 / 戻り値（`d0.l`、`d1-d7/a0-a6` 保存） |
|---|---|---|
| `0x00` | `VERSION` | API バージョン（`0x00000100` = v1.0） |
| `0x01` | `SPEAK` | `a1` = NUL 終端テキスト（Shift-JIS/UTF-8/Romaji）→ キュー残フレーム数（10 ms 単位） |
| `0x02` | `STOP` | 発話即時停止＆キュークリア → `0` |
| `0x03` | `STATUS` | キュー残フレーム数（`0` = アイドル、`>0` = 発話中） |
| `0x04` | `SET_VOICE` | `d1` = フォルマント%（`50..150`, `0`=維持, `-1`=男性, `-2`=女性）, `d2` = ピッチ%（`40..150`, `0`=維持）→ `(fmt<<16)\|pitch` |
| `0x05` | `GET_UTTS` | 累計発話数 |
| `0x06` | `GET_VOICE` | 現在の `(formant_pct << 16) \| pitch_pct` |

---

## 歌唱スコアファイル（`-singfile`）文法リファレンス

テキストファイル（最大 16 KB、Shift-JIS / UTF-8 / ASCII 対応）に空白または改行区切りで音符やコマンドを記述します。

### 基本構文
- **音符**：`<音節>:<音名><オクターブ>:<音長>[!][@<伴奏>]`
  - **音節**：ローマ字（`sa`, `ku`, `ra`, `cho`, `nn`=`ん` 等）または Shift-JIS / UTF-8 ひらがな。`-` を指定すると直前の母音を途切れさせず音程だけ変える **スラー／タイ** になります。
  - **音名**：`c` `d` `e` `f` `g` `a` `b` ＋ 臨時記号 `#`/`+`（シャープ）・`b`/`-`（フラット）＋ オクターブ `2`〜`6`（例：`a4`, `f#4`, `bb4`, `eb5`）
  - **音長**：`1`（全音符）, `2`（2分）, `4`（4分）, `8`（8分）, `16`（16分）, `32`（32分）、末尾 `.` で付点（例：`4.`, `8.`, `2.`）、末尾 **`t`** で**三連符**（例：`8t`＝8分三連符・`12`と同等、`4t`＝4分三連符・`6`と同等、`16t`＝16分三連符・`24`と同等、端数繰り越しでドリフトゼロ）。さらに **`=<cs>`** で 10 ms 単位の直接音長指定も可能（例：`=12`＝120 ms、`=8`＝80 ms、最小 10 ms。早口曲や精密同期に有効）
  - **促音・スタッカート（`!`）**：音長直後に `!` を付けると末尾 20 ms を切って歯切れを強調（例：`ze:g4:8!`）
- **休符**：`r:<音長>[@<伴奏>]`（例：`r:4`, `r:8`, `r:2@bb3M` — 休符中も Ch 6 伴奏コードを鳴らせます）
- **Ch 6 伴奏（`@<音名>[コード種]`）**：
  - 単音：`@a3`, `@d3`（選択中の単音音色で発音）
  - **1ch 4 声同時和音（YM2151 `ALG 7` 並列純正律）**：音名の後ろに 1 文字付けるだけで 1 チャンネルから 4 音を同時発音
    - `M`：メジャー三和音（例：`@bb3M`、`2:4:5:6`）
    - `m`：マイナー三和音（例：`@d3m`、`5:10:12:15`）
    - `7`：ドミナント 7th（例：`@g37`、`4:5:6:7`）
    - `s`：sus4（例：`@f3s`、`3:6:8:9`）
    - `5`：パワーコード 5th（例：`@a35`、`1:2:3:4`）

### コマンド・ディレクティブ
| 記法 | 説明 |
|---|---|
| `# ...` / `; ...` | 行コメント（無視されます） |
| `> ...` | **リアルタイム・カラオケ字幕行**（Human68k 画面で白→黄色へ歌に合わせて色ワイプ。`-video` 時は日本語禁則処理・句読点折り返し対応） |
| `! ...` | **情報表示行**（水色で即時表示・ワイプなし。曲名・クレジット・`! (イントロ)`・`! (間奏)` 等。`-video` 時に空の `!` のみを書くと歌詞行と黒バックを消去） |
| `$ <text>` | **スコア内セリフ発声行**（Koyori Zero FM 決定木＋`awa-g2p`/`-dicfile` で自然な話し声のセリフを挿入。ADPCM 伴奏・KVID 動画再生を維持したまま発声し、字幕も自動表示） |
| `t<BPM>` | テンポ指定（`t40`〜`t480`、例：`t120`） |
| `bgm <path>` | 同時再生する生 OKI ADPCM 伴奏ファイル（`-nobgm` で無効化可能） |
| `video <path>` | 同時再生する KVID 動画ファイル（`tools/encode_kvid.py` で生成、`-novideo` で無効化可能） |
| `delay <cs>` | `bgm` 再生開始から歌い出しまでの待機時間（10 ms 単位、例：`delay 232`＝2.32 秒） |
| `at <cs>` | 絶対時刻同期ウェイト（曲頭からの経過時間が `cs`×10 ms に達するまで待機。セリフ混在や長尺曲でのドリフト防止に有効） |
| `w<cs>` | 曲中での精密待機（10 ms 単位、例：`w50`＝0.50 秒） |
| `epiano` / `koto` / `bass` / `bell` | Ch 6 単音伴奏の音色切替 |
| `p` / `mp` / `mf` / `f` / `ff` | 歌声のダイナミクス（強弱。`f`/`ff`・高音域では倍音・F3/F4 を鋭く張りのある声へ、`p`/`mp` では柔らかなウィスパー寄りへ連動） |
| `breath on` / `breath off` | 休符明けブレス（息継ぎ）自動挿入＆ロングトーン語尾の息抜きの ON / OFF（既定 `on`） |
| `v0` / `v1` / `v2` / `v3` | ビブラート深さ（`v0`=OFF、`v2`=標準、`v3`=深め） |
| `tr+N` / `tr-N` | スコア内での半音移調（例：`tr+2`, `tr-1`, `tr0`） |
| `male` / `female` | 声質切替（`male`＝フォルマント 80%＋胸声ブースト、`female`＝標準 100%） |
| `formant <pct>` | スコア内でのフォルマント倍率指定（`50`〜`150`、例：`formant 80`, `formant 120`） |
| `pitch <pct>` | スコア内 `$ <text>` セリフ発声時のピッチ倍率指定（`40`〜`150`、例：`pitch 50`＝低めの男性語り、`pitch 80`＝若め） |
| `speed <pct>` | スコア内 `$ <text>` セリフ発声時の話速倍率指定（`50`〜`400`%、例：`speed 150`＝1.5 倍速） |

---

## 実測ベンチマーク（XM6 / 100% 速度）

### 1. Koyori-TTS Zero モード（`-zero`, `v1.8.6`）

| クロック | モード | デフォルト文 (2.24s) | `-stream` 開始遅延 | 長文 5.88s (`-stream`) |
|---|---|---:|---:|---|
| **25 MHz**（Z / XVI OC） | `-zero -15k`（フル 16 kHz） | **1.26s (RTF 0.56×)** | **0.07s** | **Underruns: 0** |
| **25 MHz**（Z / XVI OC） | `-zero -7k`（8 kHz ネイティブ） | **0.76s (RTF 0.33×)** | **0.04s** | **Underruns: 0** |
| **16 MHz**（XVI 実機） | `-zero -15k`（フル 16 kHz） | **1.89s (RTF 0.84×)** | **0.10s** | **Underruns: 0** |
| **16 MHz**（XVI 実機） | `-zero -7k`（8 kHz ネイティブ） | **1.15s (RTF 0.51×)** | **0.06s** | **Underruns: 0** |
| **10 MHz**（初代機） | **`-zero -7k`**（8 kHz ネイティブ） | **1.92s (RTF 0.85×)** | **0.16s** | **Underruns: 0**（全5文） |
| **10 MHz**（初代機） | `-zero -15k`（フル 16 kHz） | 3.17s (RTF 1.41×) | 0.17s | （バッチ再生推奨） |

### 2. Koyori-TTS Pico モード（`v1.5.0`）

測定例文：
- デフォルト文：`こんにちわ、こより ぴ^こです。`（153 フレーム / 2.44 秒）
- 短文：`あしたわ しごと おさめです。`（118 フレーム / 1.88 秒）
- 長文：`あしたわ しごと おさめです。そのあとに かいしゃの みんなで のみかいです。たのしみですね。`（387 フレーム / 6.19 秒）

| クロック | モード | デフォルト文 (2.44s) | 短文 (1.88s) | 長文 6.19s (`-stream`) |
|---|---|---:|---:|---|
| **25 MHz**（Z / XVI OC） | `-15k`（無劣化） | **2.07s (RTF 0.84×)** | **1.68s (RTF 0.89×)** | Start **0.33s**, **Underruns: 0** |
| **25 MHz**（Z / XVI OC） | `-half -15k` | **1.43s (RTF 0.58×)** | **1.16s (RTF 0.61×)** | Start **0.16s**, **Underruns: 0** |
| **25 MHz**（Z / XVI OC） | `-half -7k` | **1.08s (RTF 0.44×)** | **0.89s (RTF 0.47×)** | Start **0.12s**, **Underruns: 0** |
| **16 MHz**（XVI 実機） | `-half -15k` | **2.16s (RTF 0.88×)** | **1.76s (RTF 0.93×)** | Start **0.24s**, **Underruns: 0** |
| **16 MHz**（XVI 実機） | `-half -7k` | **1.62s (RTF 0.66×)** | **1.35s (RTF 0.71×)** | Start **0.18s**, **Underruns: 0** |
| **16 MHz**（XVI 実機） | `-7k`（無劣化） | 2.60s (RTF 1.06×) | 2.12s (RTF 1.12×) | （バッチ再生推奨） |
| **10 MHz**（初代機） | `-half -7k` | **2.73s (RTF 1.11×)** | **2.26s (RTF 1.20×)** | （バッチ再生推奨） |
| **10 MHz**（初代機） | `-half -15k` | **3.63s (RTF 1.48×)** | **2.95s (RTF 1.56×)** | （バッチ再生推奨） |

### 2. 最適化の歩み（デフォルト文 2.44 秒 / `-7k`）

| バージョン | 主な最適化内容 | 10 MHz | 25 MHz |
|---|---|---:|---:|
| `v1.0.0` | 初期 X68000 移植（`MULS.W` 積和） | 8.07s (3.30×) | 3.19s (1.30×) |
| `v1.1.0` | 4-bit LUT `macCol`・`cosSum` ASM・ブロック ADPCM | 6.35s (2.60×) | 2.51s (1.02×) |
| `v1.2.0` | 32 KB `MUL_4B` ＋ 6並列レジスタ常駐 ASM（22 cyc/MAC） | 5.29s (2.16×) | **2.10s (0.86×)** |
| `v1.3.0` | ハードウェア・リンクアレイチェイン DMA ストリーミング（`-stream`） | 5.29s (2.16×) | **2.09s (0.85×)** |
| `v1.4.0` | `WW` 6並列 ASM・12-bit 直接 ADPCM・`-half` 追加 | 4.98s (2.04×) | **1.97s (0.80×)** |
| `v1.5.0` | `overlapAdd` ASM・`LCOS256`・7k ADPCM ASM（`-half` 併用） | **2.73s (1.11×)** | **1.08s (0.44×)** |

---

## 技術解説

内部設計（Koyori Pico/Zero・ADPCM エンコード、RAM 3 KB の Shift-JIS オンディスク辞書、YM2151 リアルタイム FM 音声合成・歌唱、MCP による聴感チューニング環境、GVRAM 動画エンジン KVID）の詳細は [docs/index.md](docs/index.md) を参照してください。

---

## ビルド方法（Windows / PowerShell）

[elf2x68k](https://github.com/yunkya2/elf2x68k) ツールチェインを `toolchains/m68k-xelf/` に配置してビルドします。

```powershell
.\build_x68k.ps1
.\build_koyorid.ps1
```

---

## 上流リポジトリ参照元（Upstream）

本プロジェクトは以下の上流リポジトリのアルゴリズム・データ・仕様をベースに X68000 向けに移植・再構成しています（最終確認コミット）：

| リポジトリ | 参照コミット | 取り込み対象 |
|---|---|---|
| [yossy79/Koyori-TTS-Zero](https://github.com/yossy79/Koyori-TTS-Zero) | `e86a5df` (2026-12-28) | Zero 決定木・韻律モデル・波形/FM 合成の原型 |
| [yossy79/Koyori-TTS-Pico](https://github.com/yossy79/Koyori-TTS-Pico) | `19c5507` (2026-12-28) | Pico 996 B 音声モデル（KYR4） |
| [yossy79/Koyori-TTS-Nano](https://github.com/yossy79/Koyori-TTS-Nano) | `a07b6a5` (2027-01-02) | PR #7 最大 4 倍速読み上げ（`-speed` 50〜400%）の着想 |
| [ksasao/koyori-tts-pico-for-arduino](https://github.com/ksasao/koyori-tts-pico-for-arduino) | `53a4c83` (2026-12-27) | Pico 固定小数点 C++ 推論・パルス重畳加算ボコーダの原型 |
| [ksasao/koyori-tts-pico-for-msx](https://github.com/ksasao/koyori-tts-pico-for-msx) | `57bcc47` (2026-12-29) | レトロ機向け固定小数点最適化の参考 |
| [sizumita/awa-tts](https://github.com/sizumita/awa-tts) (`src/awa_g2p.cpp`) | `af1a0b2` (2026-12-27) | `awa-g2p` 漢字・英数・数字 G2P（Shift-JIS 対応移植） |

---

## ライセンス

本リポジトリは [LICENSE.md](LICENSE.md) に従います：

- **コード（`awa-g2p` 含む）**: Apache License 2.0（[licenses/LICENSE](licenses/LICENSE), [NOTICE](NOTICE)） — 漢字・英数 G2P は [awa-tts](https://github.com/sizumita/awa-tts) 由来
- **音声モデル・`koyori_tables.h`・これらを含む実行ファイル**: [Koyori Model License 2.0](licenses/LICENSE-model.md) および [Koyori Voice Terms 1.0](licenses/speakers/koyori/NOTICE.md)
- **生成音声（話者 Koyori）**: [Koyori Voice Terms 1.0](licenses/speakers/koyori/NOTICE.md)

Voice by Koyori-TTS (Koyori)
