// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <hardware/audio.h>

struct jack_pcm;

int jack_pcm_open(audio_devices_t device, const struct audio_config *config, struct jack_pcm **pcm,
                  uint32_t *period, uint32_t *latency);
void jack_pcm_close(struct jack_pcm *pcm);
audio_devices_t jack_pcm_get_device(const struct jack_pcm *pcm);
int jack_pcm_set_device(struct jack_pcm *pcm, audio_devices_t target);
void jack_pcm_standby(struct jack_pcm *pcm);
void jack_pcm_set_volume(struct jack_pcm *pcm, float left, float right);
ssize_t jack_pcm_write(struct jack_pcm *pcm, const void *buffer, size_t bytes);
int jack_pcm_position(struct jack_pcm *pcm, uint64_t *frames, struct timespec *timestamp);
