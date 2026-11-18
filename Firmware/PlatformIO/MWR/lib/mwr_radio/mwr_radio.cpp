#include <Arduino.h>
#include "Audio.h"
#include "mwr_radio.h"

Audio audio;

void MWRadio::init(int DOUT, int BLCK, int LRC, int GAIN, int SDP)
{
  // audioI2S 2.0.6 allocates its input buffer (8KB) and I2S DMA buffers from
  // internal RAM by default (no PSRAM on this board) — the same configuration
  // the original project shipped. No buffer sizing needed here. Do NOT
  // upgrade the library to 3.3+/4.x (PSRAM-first buffers OOM this board) or
  // to 3.x on an IDF-5 core (different I2S driver, heap-corruption crashes
  // observed — see platformio.ini).
  pinMode(GAIN,OUTPUT);
  pinMode(SDP, OUTPUT);
  digitalWrite(GAIN,HIGH);
  digitalWrite(SDP,HIGH);
  audio.setPinout(BLCK, LRC, DOUT);
}
void MWRadio::setStation(String URL)
{
  audio.connecttohost(URL.c_str());
}
void MWRadio::setVolume(int VOL)
{
  audio.setVolume(VOL);
}
void MWRadio::play()
{
  audio.loop();
}
