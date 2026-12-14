// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <hardware/audio.h>

static inline bool is_jack(audio_devices_t device)
{
    return device == AUDIO_DEVICE_OUT_WIRED_HEADPHONE || device == AUDIO_DEVICE_OUT_WIRED_HEADSET;
}

int jack_stream_open(audio_devices_t device, const struct audio_config *config,
                     struct audio_stream_out **out);
bool jack_stream_close(struct audio_stream_out *out);
