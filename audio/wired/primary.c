// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 The LineageOS Project

#define LOG_TAG "ExynosJack"
#include <dlfcn.h>
#include <errno.h>
#include <hardware/audio.h>
#include <log/log.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "stream.h"

#ifdef __LP64__
#define PRIMARY_HAL "/vendor/lib64/hw/audio.primary.universal9810.so"
#else
#define PRIMARY_HAL "/vendor/lib/hw/audio.primary.universal9810.so"
#endif

/* Load the existing HAL once. Looking up "primary" again would load us. */
static pthread_once_t load_once = PTHREAD_ONCE_INIT;
static const hw_module_t *primary;

static void load_primary(void)
{
    void *handle = dlopen(PRIMARY_HAL, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        ALOGE("Cannot open %s: %s", PRIMARY_HAL, dlerror());
        return;
    }
    const hw_module_t *module = dlsym(handle, HAL_MODULE_INFO_SYM_AS_STR);
    if (!module || !module->methods || !module->methods->open ||
            strcmp(module->id, AUDIO_HARDWARE_MODULE_ID)) {
        ALOGE("Invalid Exynos primary module");
        dlclose(handle);
        return;
    }
    primary = module;
}

/* Forward the Exynos v2 callbacks with their original device pointer. */
struct jack_device {
    audio_hw_device_t base;
    audio_hw_device_t *primary;
};

static audio_hw_device_t *backend(const audio_hw_device_t *dev)
{
    return ((const struct jack_device *)dev)->primary;
}

static int open_output(audio_hw_device_t *dev, audio_io_handle_t handle, audio_devices_t devices,
                       audio_output_flags_t flags, struct audio_config *config,
                       struct audio_stream_out **out, const char *address)
{
    if (flags == AUDIO_OUTPUT_FLAG_DIRECT && is_jack(devices))
        return jack_stream_open(devices, config, out);
    return backend(dev)->open_output_stream(backend(dev), handle, devices, flags, config, out,
                                            address);
}

static void close_output(audio_hw_device_t *dev, struct audio_stream_out *out)
{
    if (!jack_stream_close(out))
        backend(dev)->close_output_stream(backend(dev), out);
}

static int open_input(audio_hw_device_t *dev, audio_io_handle_t handle, audio_devices_t devices,
                      struct audio_config *config, struct audio_stream_in **in,
                      audio_input_flags_t flags, const char *address, audio_source_t source)
{
    return backend(dev)->open_input_stream(backend(dev), handle, devices, config, in, flags,
                                           address, source);
}

static void close_input(audio_hw_device_t *dev, struct audio_stream_in *in)
{
    backend(dev)->close_input_stream(backend(dev), in);
}

static uint32_t supported_devices(const audio_hw_device_t *dev)
{
    return backend(dev)->get_supported_devices(backend(dev));
}

static int init_check(const audio_hw_device_t *dev)
{
    return backend(dev)->init_check(backend(dev));
}

static int set_mode(audio_hw_device_t *dev, audio_mode_t mode)
{
    return backend(dev)->set_mode(backend(dev), mode);
}

static int set_voice_volume(audio_hw_device_t *dev, float volume)
{
    return backend(dev)->set_voice_volume(backend(dev), volume);
}

static int set_mic_mute(audio_hw_device_t *dev, bool mute)
{
    return backend(dev)->set_mic_mute(backend(dev), mute);
}

static int get_mic_mute(const audio_hw_device_t *dev, bool *mute)
{
    return backend(dev)->get_mic_mute(backend(dev), mute);
}

static int set_parameters(audio_hw_device_t *dev, const char *pairs)
{
    return backend(dev)->set_parameters(backend(dev), pairs);
}

static char *get_parameters(const audio_hw_device_t *dev, const char *keys)
{
    return backend(dev)->get_parameters(backend(dev), keys);
}

static size_t input_buffer_size(const audio_hw_device_t *dev, const struct audio_config *config)
{
    return backend(dev)->get_input_buffer_size(backend(dev), config);
}

static int get_microphones(const audio_hw_device_t *dev,
                           struct audio_microphone_characteristic_t *array, size_t *count)
{
    return backend(dev)->get_microphones(backend(dev), array, count);
}

static int dump_device(const audio_hw_device_t *dev, int fd)
{
    return backend(dev)->dump(backend(dev), fd);
}

static int close_device(hw_device_t *device)
{
    struct jack_device *dev = (struct jack_device *)device;
    int status = audio_hw_device_close(dev->primary);
    free(dev);
    return status;
}

static int open_device(const hw_module_t *module, const char *name, hw_device_t **result)
{
    *result = NULL;
    if (strcmp(name, AUDIO_HARDWARE_INTERFACE))
        return -EINVAL;
    pthread_once(&load_once, load_primary);
    if (!primary)
        return -ENODEV;

    struct jack_device *dev = calloc(1, sizeof(*dev));
    if (!dev)
        return -ENOMEM;
    int status = audio_hw_device_open(primary, &dev->primary);
    if (status) {
        free(dev);
        return status;
    }
    dev->base = (audio_hw_device_t) {
        .common = {
            .tag = HARDWARE_DEVICE_TAG,
            .version = AUDIO_DEVICE_API_VERSION_2_0,
            .module = (hw_module_t *)module,
            .close = close_device,
        },
        .get_supported_devices = supported_devices,
        .init_check = init_check,
        .set_voice_volume = set_voice_volume,
        .set_mode = set_mode,
        .set_mic_mute = set_mic_mute,
        .get_mic_mute = get_mic_mute,
        .set_parameters = set_parameters,
        .get_parameters = get_parameters,
        .get_input_buffer_size = input_buffer_size,
        .open_output_stream = open_output,
        .close_output_stream = close_output,
        .open_input_stream = open_input,
        .close_input_stream = close_input,
        .get_microphones = get_microphones,
        .dump = dump_device,
    };
    *result = &dev->base.common;
    ALOGI("Wired PCM adapter ready");
    return 0;
}

static struct hw_module_methods_t methods = { .open = open_device };

struct audio_module HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = AUDIO_MODULE_API_VERSION_CURRENT,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = AUDIO_HARDWARE_MODULE_ID,
        .name = "Exynos9810 primary audio with wired PCM",
        .author = "The LineageOS Project",
        .methods = &methods,
    },
};
