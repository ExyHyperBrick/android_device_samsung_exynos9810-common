/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "JackEqualizer.h"
#include "OutputEqualizerFilters.h"

#include <cstring>
#include <mutex>
#include <new>

using output_equalizer::FilterBank;
using output_equalizer::FilterSettings;

namespace {
// The legacy effect and the primary HAL run in the same HIDL service.
// Share only coefficients. Filter history belongs to each playback stream.
std::mutex profileLock;
const void* profileOwner = nullptr;
output_equalizer::ProfileSettings published;
FilterSettings at192, at384;

int32_t readSample(const uint8_t* input, size_t width) {
    if (width == 3) {
        // ALSA S24_LE carries the signed 24-bit sample in a 32-bit word.
        const int32_t bits = input[0] | (input[1] << 8) | (input[2] << 16);
        return (bits ^ 0x800000) - 0x800000;
    }
    int32_t sample;
    std::memcpy(&sample, input, sizeof(sample));
    return sample;
}
}  // namespace

namespace output_equalizer {
void publishJackProfile(const void* owner, const ProfileSettings& settings) {
    std::lock_guard guard(profileLock);
    if (profileOwner == owner && settings.enabled == published.enabled &&
        settings.gains == published.gains) return;

    // Keep coefficient and headroom calculations outside the PCM write loop.
    profileOwner = owner;
    published = settings;
    at192 = makeFilters(settings, 192000);
    at384 = makeFilters(settings, 384000);
}

void clearJackProfile(const void* owner) {
    std::lock_guard guard(profileLock);
    if (owner != profileOwner) return;
    profileOwner = nullptr;
    at192 = {};
    at384 = {};
}
}  // namespace output_equalizer

struct jack_eq {
    explicit jack_eq(uint32_t rate) : width(rate == 192000 ? 3 : 4) {
        current.transitionFrames = rate / 50;  // 20 ms at either sample rate.
    }

    const size_t width;
    FilterBank current, pending;
    size_t rendered = 0, filtered = 0;
    uint64_t total = 0;

    size_t run(FilterBank& bank, const uint8_t* input, size_t frames,
               int32_t* output, const float* gain) const {
        const double scale = width == 3 ? 8388608.0 : 2147483648.0;
        size_t count = 0;
        bank.beginTransition();
        for (size_t frame = 0; frame < frames; ++frame) {
            const bool fading = bank.fadeRemaining != 0;
            const bool active = fading || !bank.chains[bank.current].settings.flat;
            for (size_t ch = 0; ch < 2; ++ch, input += width) {
                const int32_t sample = readSample(input, width);
                if (!active) {
                    if (output) *output++ = static_cast<int32_t>(sample * static_cast<double>(gain[ch]));
                    continue;
                }
                const double value = bank.sample(sample / scale, ch);
                if (output) {
                    // Apply volume last so mute also silences the filter tail.
                    const double scaled = std::round(value * scale * gain[ch]);
                    *output++ = static_cast<int32_t>(std::clamp(scaled, -scale, scale - 1.0));
                }
            }
            if (active) ++count;
            if (fading) {
                bank.advance();
                if (bank.fadeRemaining == 0) bank.beginTransition();
            }
        }
        return count;
    }
};

jack_eq* jack_eq_create(uint32_t rate) {
    if (rate != 192000 && rate != 384000) return nullptr;
    return new (std::nothrow) jack_eq(rate);
}

void jack_eq_destroy(jack_eq* eq) {
    delete eq;
}

uint64_t jack_eq_reset(jack_eq* eq) {
    const auto total = eq->total;
    eq->current.clear();
    eq->pending.clear();
    eq->total = eq->rendered = eq->filtered = 0;
    return total;
}

void jack_eq_render(jack_eq* eq, const uint8_t* input, int32_t* output,
                    size_t frames, const float gain[2]) {
    eq->pending = eq->current;
    {
        // Never block a PCM write behind an EQ command. Retry next buffer.
        std::unique_lock lock(profileLock, std::try_to_lock);
        if (lock) eq->pending.desired = eq->width == 3 ? at192 : at384;
    }
    eq->rendered = frames;
    eq->filtered = eq->run(eq->pending, input, frames, output, gain);
}

void jack_eq_commit(jack_eq* eq, const uint8_t* input, size_t accepted) {
    if (accepted == 0) return;
    if (accepted == eq->rendered) {
        eq->current = eq->pending;
        eq->total += eq->filtered;
    } else {
        // A short write leaves the suffix with the caller. Advance only through
        // samples actually played, using the same snapshot as the original render.
        eq->current.desired = eq->pending.desired;
        eq->total += eq->run(eq->current, input, accepted, nullptr, nullptr);
    }
}
