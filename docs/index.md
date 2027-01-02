# Koyori-TTS for X68000 技術解説

SHARP X68000（10 MHz MC68000 / Human68k）上で、漢字かな混じりの日本語テキストを読み上げ、さらに YM2151 (OPM) によるリアルタイム歌唱・GVRAM 動画再生・常駐ドライバ化まで行う内部設計を全 6 回で解説しています。

## 記事一覧

1. [第1回：X68000 で動く日本語音声合成の全体設計と ADPCM エンジン](./01_koyori_zero_and_adpcm.md)
   全体構成、Koyori-TTS Pico（乗算テーブル化による `MULS.W` 回避）、Koyori-TTS Zero（決定木＋飽和加算アセンブラ）、OKI MSM6258V ADPCM エンコードと Linked-Array-Chain DMA 再生。
2. [第2回：Shift-JIS 日本語 G2P と RAM 3 KB で動く SudachiDict 圧縮辞書](./02_sjis_g2p_and_sudachi_dic.md)
   121 KB〜6.05 MB の 4 段階外部辞書、MC68000 ビッグエンディアン `KDIC` オンディスク二分探索、SudachiDict `left_id == -1` 連濁バグの解析と修正。
3. [第3回：YM2151 (OPM) リアルタイム FM 音声合成と歌唱エンジン](./03_ym2151_fm_and_singing.md)
   YM2151 全 8ch 配置、Chowning 連続フォルマント FM、Ch 4 の +1 オクターブ＆`MUL=0` トリック、4.000 MHz `KC/KF` 補正、1ch 4 声純正律和音、声ガチャ研究室 `utau-2` から着想を得たブレス・強弱声質・しゃくり・子音先行発声、ADPCM 伴奏同時再生と 3 色カラオケ表示。
4. [第4回：AI エージェントが X68000 の音を聴きながらチューニングする開発環境](./04_ai_audio_tuning_workflow.md)
   `ix68k` を操作する `x68k-emulator` MCP と `win-audio-mcp`（WASAPI ループバック録音）を使った自動聴き比べ・調整ループ、および `demucs` ボーカル分離との相互相関検証。
5. [第5回：10 MHz の X68000 で YM2151 歌唱と同時再生する GVRAM 動画エンジン KVID](./05_kvid_gvram_video.md)
   バイト境界差分 RLE 圧縮 `KVID`、MC68000 ASM デコーダ（`move.l` 2 px 同時塗り）、256×256 モード＋PAR 補正、TVRAM プレーン 2（`0xE40000`）＋パレット RAM 直書きによる文字幅限定黒バック字幕。
6. [第6回：Human68k 常駐 FM 音声合成ドライバ `koyorid.x` の設計](./06_koyorid_tsr.md)
   `NUL` デバイスチェーン動的リンク、YM2151 Timer-B 10 ms 割り込み（`rte`）、ゼロ-CRT・ゼロ-libc による常駐 90.2 KB 化、クライアント側オンディスク `DIC.DAT` 連携、外部アプリ向け `TRAP #6` API と C / `AS.X` サンプル。
