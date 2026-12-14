/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
namespace output_equalizer {
struct ProfileSettings;
void publishJackProfile(const void* owner, const ProfileSettings& settings);
void clearJackProfile(const void* owner);
}  // namespace output_equalizer

extern "C" {
#endif

struct jack_eq;
struct jack_eq* jack_eq_create(uint32_t rate);
void jack_eq_destroy(struct jack_eq* eq);
uint64_t jack_eq_reset(struct jack_eq* eq);

/* Serialize with the PCM stream. Commit only the prefix accepted by ALSA. */
void jack_eq_render(struct jack_eq* eq, const uint8_t* input, int32_t* output,
                    size_t frames, const float gain[2]);
void jack_eq_commit(struct jack_eq* eq, const uint8_t* input, size_t accepted);

#ifdef __cplusplus
}
#endif
