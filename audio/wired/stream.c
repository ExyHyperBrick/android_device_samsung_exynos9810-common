// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The LineageOS Project

#include <cutils/str_parms.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stream.h"
#include "../proxy/jack.h"

struct jack_stream {
    struct audio_stream_out out;
    struct jack_pcm *pcm;
    audio_devices_t device;
    uint32_t rate;
    audio_format_t format;
    uint32_t period;
    uint32_t latency;
};

static const struct jack_stream *jack(const void *stream)
{
    return stream;
}

static uint32_t rate(const struct audio_stream *s) { return jack(s)->rate; }
static audio_format_t format(const struct audio_stream *s) { return jack(s)->format; }
static audio_devices_t device(const struct audio_stream *s) { return jack(s)->device; }
static uint32_t latency(const struct audio_stream_out *s) { return jack(s)->latency; }
static audio_channel_mask_t channels(const struct audio_stream *s) { return AUDIO_CHANNEL_OUT_STEREO; }
static int set_rate(struct audio_stream *s, uint32_t value) { return -ENOSYS; }
static int set_format(struct audio_stream *s, audio_format_t value) { return -ENOSYS; }
static int effect(const struct audio_stream *s, effect_handle_t handle) { return -ENOSYS; }
static int next_timestamp(const struct audio_stream_out *s, int64_t *value) { return -ENOSYS; }

static size_t buffer_size(const struct audio_stream *s)
{
    return jack(s)->period * 2 * audio_bytes_per_sample(format(s));
}

static int standby(struct audio_stream *s)
{
    jack_pcm_standby(jack(s)->pcm);
    return 0;
}

static int set_device(struct audio_stream *s, audio_devices_t target)
{
    if (device(s) == target)
        return 0;
    standby(s);
    return target == AUDIO_DEVICE_NONE ? 0 : -EINVAL;
}

static int set_parameters(struct audio_stream *s, const char *kv)
{
    struct str_parms *params = str_parms_create_str(kv);
    int target;
    int status = 0;
    if (!params)
        return -ENOMEM;
    if (str_parms_get_int(params, AUDIO_PARAMETER_STREAM_ROUTING, &target) >= 0)
        status = set_device(s, target);
    str_parms_destroy(params);
    return status;
}

static char *get_parameters(const struct audio_stream *s, const char *keys)
{
    struct str_parms *query = str_parms_create_str(keys);
    struct str_parms *reply = str_parms_create();
    if (!query || !reply) {
        if (query) str_parms_destroy(query);
        if (reply) str_parms_destroy(reply);
        return strdup("");
    }
    if (str_parms_has_key(query, AUDIO_PARAMETER_STREAM_SUP_FORMATS))
        str_parms_add_str(reply, AUDIO_PARAMETER_STREAM_SUP_FORMATS,
                format(s) == AUDIO_FORMAT_PCM_24_BIT_PACKED ?
                        "AUDIO_FORMAT_PCM_24_BIT_PACKED" : "AUDIO_FORMAT_PCM_32_BIT");
    if (str_parms_has_key(query, AUDIO_PARAMETER_STREAM_SUP_CHANNELS))
        str_parms_add_str(reply, AUDIO_PARAMETER_STREAM_SUP_CHANNELS, "AUDIO_CHANNEL_OUT_STEREO");
    if (str_parms_has_key(query, AUDIO_PARAMETER_STREAM_SUP_SAMPLING_RATES))
        str_parms_add_int(reply, AUDIO_PARAMETER_STREAM_SUP_SAMPLING_RATES, rate(s));
    if (str_parms_has_key(query, AUDIO_PARAMETER_STREAM_ROUTING))
        str_parms_add_int(reply, AUDIO_PARAMETER_STREAM_ROUTING, device(s));
    char *result = str_parms_to_str(reply);
    str_parms_destroy(query);
    str_parms_destroy(reply);
    return result;
}

static int set_volume(struct audio_stream_out *s, float left, float right)
{
    jack_pcm_set_volume(jack(s)->pcm, left, right);
    return 0;
}

static ssize_t write_frames(struct audio_stream_out *s, const void *data, size_t size)
{
    return jack_pcm_write(jack(s)->pcm, data, size);
}

static int position(const struct audio_stream_out *s, uint64_t *frames, struct timespec *timestamp)
{
    return jack_pcm_position(jack(s)->pcm, frames, timestamp);
}

static int render_position(const struct audio_stream_out *s, uint32_t *frames)
{
    struct timespec ts;
    uint64_t value = 0;
    int status = position(s, &value, &ts);
    *frames = (uint32_t)value;
    return status;
}

static int dump_stream(const struct audio_stream *s, int fd)
{
    dprintf(fd, "Exynos wired PCM %u Hz format %#x device %#x\n", rate(s), format(s), device(s));
    return 0;
}

int jack_stream_open(audio_devices_t target, const struct audio_config *config,
                     struct audio_stream_out **out)
{
    *out = NULL;
    struct jack_stream *s = calloc(1, sizeof(*s));
    if (!s)
        return -ENOMEM;
    int status = jack_pcm_open(target, config, &s->pcm, &s->period, &s->latency);
    if (status) {
        free(s);
        return status;
    }
    s->device = target;
    s->rate = config->sample_rate;
    s->format = config->format;
    s->out = (struct audio_stream_out) {
        .common = {
            .get_sample_rate = rate,
            .set_sample_rate = set_rate,
            .get_buffer_size = buffer_size,
            .get_channels = channels,
            .get_format = format,
            .set_format = set_format,
            .standby = standby,
            .dump = dump_stream,
            .get_device = device,
            .set_device = set_device,
            .set_parameters = set_parameters,
            .get_parameters = get_parameters,
            .add_audio_effect = effect,
            .remove_audio_effect = effect,
        },
        .get_latency = latency,
        .set_volume = set_volume,
        .write = write_frames,
        .get_render_position = render_position,
        .get_next_write_timestamp = next_timestamp,
        .get_presentation_position = position,
    };
    *out = &s->out;
    return 0;
}

bool jack_stream_close(struct audio_stream_out *out)
{
    if (!out || out->write != write_frames)
        return false;
    jack_pcm_close(jack(out)->pcm);
    free(out);
    return true;
}
