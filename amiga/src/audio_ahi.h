// SPDX-License-Identifier: GPL-3.0-only
// See LICENSE in the repository root.
// AHI audio backend: implements SDL_OpenAudioDevice / Close / Pause / Lock / Unlock (declared in <SDL_audio.h>) on
// ahi.device. Link audio_ahi.cpp instead of the audio stubs in host_headless.cpp. See audio_ahi.cpp for the design.
#pragma once
#include <SDL.h>

// Closes the device if it is open (Host_Shutdown). Same task as the opener.
void AudioAhi_CloseAll();
