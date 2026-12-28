// SPDX-License-Identifier: Apache-2.0
// Koyori-TTS Pico for Arduino (非公式の移植版)
//
//   #include <KoyoriPico.h>
//   void setup() {
//     KoyoriPico.begin();                    // D9 からPWMで音声を出す
//     KoyoriPico.say(F("こんにちわ。"));
//   }
//
// 対象: ATmega328P 16MHz (Arduino Uno R3, Nano など)、ATmega32U4 16MHz (Leonardo, Micro など)
// 使う資源: D9、タイマー1 (PWM)、タイマー2 または 3 (16kHzの割り込み。3は32U4の場合)
#pragma once
#include <Arduino.h>

// 1回の say() で扱える音素の数 (休止を含む、最大254)。1音素につきRAMを2バイト使う
#ifndef KOYORI_MAX_PHONES
#define KOYORI_MAX_PHONES 128
#endif

class KoyoriPicoClass {
 public:
  // 音声出力を準備する。約0.13秒かかる
  void begin();
  // 文を読み上げ、終わるまで戻らない。読めない文字がある、または長すぎるときは何も喋らず false を返す
  bool say(const char *text) { return speak(text, false); }
  bool say(const String &text) { return speak(text.c_str(), false); }
  bool say(const __FlashStringHelper *text) { return speak(reinterpret_cast<const char *>(text), true); }
  // 使ったタイマーをArduinoの初期設定に戻し、D9を入力にする。再び使うときは begin() を呼ぶ
  void end();
  // 直前の say() で計算が再生に間に合わなかったフレームの数 (通常は0)
  uint16_t underruns() const { return late; }

 private:
  bool speak(const char *text, bool flash);
  uint16_t late = 0;
  bool ready = false;
};
extern KoyoriPicoClass KoyoriPico;
