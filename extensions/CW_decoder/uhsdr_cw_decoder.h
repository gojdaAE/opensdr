/*
 * OpenSDR Modern Adaptive CW Decoder
 * Exact-frequency Hann matched filter + AFC pitch tracker + dB Schmitt trigger +
 * instant-lock bimodal WPM estimator + Latin/Cyrillic Morse token streaming.
 */

#ifndef AUDIO_CW_CW_DECODER_H_
#define AUDIO_CW_CW_DECODER_H_

#include "kiwi.h"
#include "datatypes.h"

#include <stdint.h>
#include <math.h>

typedef float float32_t;

void CwDecode_RxProcessor(int rx_chan, int chan, int nsamps, TYPEMONO16 *samps);
void CwDecode_Init(int rx_chan, int wpm = 0, int training_interval = 0);
void CwDecode_Reset(int rx_chan);
void CwDecode_pboff(int rx_chan, u4_t pboff);
void CwDecode_passband(int rx_chan, int pb_lo, int pb_hi, int pboff);
void CwDecode_afc(int rx_chan, int enable);
void CwDecode_wsc(int rx_chan, int wsc);
void CwDecode_threshold(int rx_chan, int type, int param);
void CwDecode_wpm(int rx_chan, int wpm, int training_interval = 0);

#endif /* AUDIO_CW_CW_DECODER_H_ */
