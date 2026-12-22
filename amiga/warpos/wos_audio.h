// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// The WarpOS sound backend beside the calls of src/audio_ahi.h (wos_audio.cpp).
#ifndef _WARPOS_WOS_AUDIO_H_
#define _WARPOS_WOS_AUDIO_H_

void WosAudio_Feed();                    // mixes what the player needs next; cheap when nothing is due
unsigned long WosAudio_TakeUnderruns();  // times the player overtook the mixer since the last call

#endif  // _WARPOS_WOS_AUDIO_H_
