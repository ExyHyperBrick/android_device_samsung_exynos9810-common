/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include "OutputEqualizerInterface.h"

namespace output_equalizer {
constexpr double kPi = 3.14159265358979323846;
constexpr double kQ = 1.0;

struct Coefficients {
    double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    bool operator==(const Coefficients& other) const {
        return b0 == other.b0 && b1 == other.b1 && b2 == other.b2 &&
               a1 == other.a1 && a2 == other.a2;
    }
};
struct FilterSettings {
    std::array<Coefficients, kBandCount> bands{};
    double preamp = 1.0;
    bool flat = true;
    bool operator==(const FilterSettings& other) const {
        return bands == other.bands && preamp == other.preamp && flat == other.flat;
    }
};
struct FilterState { double z1 = 0.0, z2 = 0.0; };
struct FilterChain {
    FilterSettings settings{};
    std::array<std::array<FilterState, kBandCount>, 2> channels{};

    double process(double input, size_t channel) {
        if (settings.flat) return input;
        double sample = input * settings.preamp;
        for (size_t i = 0; i < kBandCount; ++i) {
            const auto& c = settings.bands[i];
            auto& state = channels[channel][i];
            const double output = c.b0 * sample + state.z1;
            state.z1 = c.b1 * sample - c.a1 * output + state.z2;
            state.z2 = c.b2 * sample - c.a2 * output;
            // Flush the inaudible tail to avoid denormal arithmetic on ARM.
            if (std::abs(state.z1) < 1.0e-30) state.z1 = 0.0;
            if (std::abs(state.z2) < 1.0e-30) state.z2 = 0.0;
            sample = output;
        }
        return sample;
    }
};

inline double responseGain(const FilterSettings& settings, double omega) {
    const double cosine = std::cos(omega), sine = std::sin(omega);
    const double cosine2 = std::cos(2 * omega), sine2 = std::sin(2 * omega);
    double power = 1.0;
    for (const auto& c : settings.bands) {
        const double nr = c.b0 + c.b1 * cosine + c.b2 * cosine2;
        const double ni = c.b1 * sine + c.b2 * sine2;
        const double dr = 1.0 + c.a1 * cosine + c.a2 * cosine2;
        const double di = c.a1 * sine + c.a2 * sine2;
        power *= (nr * nr + ni * ni) / (dr * dr + di * di);
    }
    return std::sqrt(power);
}
inline double headroom(const FilterSettings& settings, uint32_t sampleRate) {
    double peak = 1.0;
    const double nyquist = sampleRate / 2.0;
    constexpr int kGridPoints = 256;
    for (int i = 0; i <= kGridPoints; ++i) {
        const double fraction = static_cast<double>(i) / kGridPoints;
        peak = std::max(peak, responseGain(settings, kPi * fraction));
        const double frequency = 10.0 * std::pow(nyquist / 10.0, fraction);
        peak = std::max(peak, responseGain(settings, 2 * kPi * frequency / sampleRate));
    }
    for (int32_t frequency : kFrequenciesHz) {
        if (frequency < nyquist) {
            peak = std::max(peak, responseGain(settings, 2 * kPi * frequency / sampleRate));
        }
    }
    // One dB beyond the estimated response reduces inter-grid and transient overshoot.
    return std::pow(10.0, -1.0 / 20.0) / peak;
}
inline FilterSettings makeFilters(const ProfileSettings& profile, uint32_t sampleRate) {
    FilterSettings result;
    if (profile.enabled == 0) return result;
    bool positiveGain = false;
    for (size_t i = 0; i < kBandCount; ++i) {
        const int gain = profile.gains[i];
        const double frequency = kFrequenciesHz[i];
        if (gain == 0 || frequency >= sampleRate / 2.0) continue;
        result.flat = false;
        positiveGain |= gain > 0;
        // RBJ peaking-EQ coefficients; unavailable bands remain unity.
        const double amplitude = std::pow(10.0, gain / 40.0);
        const double omega = 2.0 * kPi * frequency / sampleRate;
        const double alpha = std::sin(omega) / (2.0 * kQ);
        const double cosine = std::cos(omega);
        const double a0 = 1.0 + alpha / amplitude;
        result.bands[i] = {(1.0 + alpha * amplitude) / a0, -2.0 * cosine / a0,
                          (1.0 - alpha * amplitude) / a0, -2.0 * cosine / a0,
                          (1.0 - alpha / amplitude) / a0};
    }
    if (positiveGain) result.preamp = headroom(result, sampleRate);
    return result;
}

struct FilterBank {
    std::array<FilterChain, 2> chains{};
    FilterSettings desired{};
    size_t current = 0;
    uint32_t transitionFrames = 960;
    uint32_t fadeRemaining = 0;

    void clear() {
        chains = {};
        desired = {};
        current = 0;
        fadeRemaining = 0;
    }
    void beginTransition() {
        if (fadeRemaining != 0 || chains[current].settings == desired) return;
        chains[1 - current] = {};
        chains[1 - current].settings = desired;
        fadeRemaining = transitionFrames;
    }
    double sample(double input, size_t channel) {
        if (!std::isfinite(input)) input = 0.0;
        const double oldSample = chains[current].process(input, channel);
        if (fadeRemaining == 0) return oldSample;
        const double newSample = chains[1 - current].process(input, channel);
        const double mix = (transitionFrames - fadeRemaining + 1.0) / transitionFrames;
        return oldSample + (newSample - oldSample) * mix;
    }
    void advance() {
        if (fadeRemaining != 0 && --fadeRemaining == 0) current = 1 - current;
    }
    bool settled() const {
        return fadeRemaining == 0 && chains[current].settings == desired;
    }
};
}  // namespace output_equalizer
