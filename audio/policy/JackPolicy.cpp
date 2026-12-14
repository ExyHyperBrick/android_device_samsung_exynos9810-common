/*
 * Copyright (C) 2009 The Android Open Source Project
 * Copyright (C) 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include <AudioPolicyManager.h>

namespace android {
namespace {

constexpr char kJackProfile[] = "exynos9810-wired-hifi";

bool isJack(audio_devices_t type) {
    return type == AUDIO_DEVICE_OUT_WIRED_HEADSET || type == AUDIO_DEVICE_OUT_WIRED_HEADPHONE;
}

bool isHiRes(const audio_config_t& config) {
    return config.channel_mask == AUDIO_CHANNEL_OUT_STEREO &&
            ((config.sample_rate == 192000 && config.format == AUDIO_FORMAT_PCM_24_BIT_PACKED) ||
             (config.sample_rate == 384000 && config.format == AUDIO_FORMAT_PCM_32_BIT));
}

class JackPolicy final : public AudioPolicyManager {
public:
    using AudioPolicyManager::AudioPolicyManager;

    status_t getOutputForAttr(const audio_attributes_t* attr, audio_io_handle_t* output,
            audio_session_t session, audio_stream_type_t* stream, const AttributionSourceState& src,
            audio_config_t* config, audio_output_flags_t* flags, DeviceIdVector* devices,
            audio_port_handle_t* port, std::vector<audio_io_handle_t>* secondary,
            output_type_t* type, bool* spatialized, bool* bitPerfect) override {
        const auto select = [&](audio_output_flags_t* request) {
            return AudioPolicyManager::getOutputForAttr(attr, output, session, stream, src, config,
                    request, devices, port, secondary, type, spatialized, bitPerfect);
        };
        if (attr == nullptr || attr->usage != AUDIO_USAGE_MEDIA || !isHiRes(*config) ||
                (*flags != AUDIO_OUTPUT_FLAG_NONE && *flags != AUDIO_OUTPUT_FLAG_DEEP_BUFFER) ||
                *port != AUDIO_PORT_HANDLE_NONE || !usesJack(*attr, src.uid, *devices, *config)) {
            return select(flags);
        }

        // APM skips ordinary stereo at 192 kHz. Keep DIRECT local so AudioTrack can
        // recreate a mixed track if another stream takes over the shared codec.
        if (codecAvailable()) {
            const auto savedConfig = *config;
            const auto savedDevices = *devices;
            const auto savedStream = *stream;
            auto direct = AUDIO_OUTPUT_FLAG_DIRECT;
            const status_t status = select(&direct);
            if (status != INVALID_OPERATION || *port != AUDIO_PORT_HANDLE_NONE) return status;
            // A failed open above 192 kHz can replace the caller's format and route.
            *config = savedConfig;
            *devices = savedDevices;
            *stream = savedStream;
        }

        // Without DEEP_BUFFER, APM automatically tries DIRECT again above 192 kHz.
        auto mixed = AUDIO_OUTPUT_FLAG_DEEP_BUFFER;
        return select(&mixed);
    }

    status_t startOutput(audio_port_handle_t port, float* volume, bool* muted) override {
        const auto status = AudioPolicyManager::startOutput(port, volume, muted);
        if (status == OK) {
            const auto output = mOutputs.getOutputForClient(port);
            if (output && mPrimaryOutput && !isJackOutput(output) &&
                    output->sharesHwModuleWith(mPrimaryOutput)) {
                releaseJack();
            }
        }
        return status;
    }

    status_t startInput(audio_port_handle_t port) override {
        const auto status = AudioPolicyManager::startInput(port);
        if (status == OK) {
            const auto input = mInputs.getInputForClient(port);
            if (input && input->getModuleHandle() == mPrimaryModuleHandle) releaseJack();
        }
        return status;
    }

    void setPhoneState(audio_mode_t state) override {
        AudioPolicyManager::setPhoneState(state);
        if (mEngine->getPhoneState() != AUDIO_MODE_NORMAL) releaseJack();
    }

    status_t setMasterMono(bool mono) override {
        const auto status = AudioPolicyManager::setMasterMono(mono);
        if (status == OK && mono) releaseJack();
        return status;
    }

private:
    bool usesJack(audio_attributes_t attr, uid_t uid, const DeviceIdVector& devices,
            const audio_config_t& config) {
        if (devices.size() > 1) return false;
        const auto id = getFirstDeviceId(devices);
        audio_devices_t type;
        if (id != AUDIO_PORT_HANDLE_NONE) {
            const auto preferred = mAvailableOutputDevices.getDeviceFromId(id);
            if (!preferred) return false;
            type = preferred->type();
        } else {
            // getDevicesForAttributes also accepts capture queries.
            attr.source = AUDIO_SOURCE_INVALID;
            AudioDeviceTypeAddrVector route;
            if (getDevicesForAttributes(attr, uid, false, &route) != OK || route.size() != 1) {
                return false;
            }
            type = route.front().mType;
        }
        if (!isJack(type)) return false;
        const auto targets = mAvailableOutputDevices.getDevicesFromType(type);
        if (targets.size() != 1) return false;
        const auto profile = getProfileForOutput(targets, config.sample_rate, config.format,
                config.channel_mask, AUDIO_OUTPUT_FLAG_DIRECT, true /* directOnly */);
        return profile && profile->getTagName() == kJackProfile;
    }

    static bool isJackOutput(const sp<SwAudioOutputDescriptor>& output) {
        return output->mProfile && output->mProfile->getTagName() == kJackProfile;
    }

    bool codecAvailable() const {
        if (!mPrimaryOutput || mMasterMono || mEngine->getPhoneState() != AUDIO_MODE_NORMAL ||
                !mPolicyMixes.isEmpty()) return false;
        for (size_t i = 0; i < mOutputs.size(); ++i) {
            const auto& output = mOutputs.valueAt(i);
            if (isJackOutput(output) ||
                    (output->isActive() && output->sharesHwModuleWith(mPrimaryOutput))) return false;
        }
        for (size_t i = 0; i < mInputs.size(); ++i) {
            const auto& input = mInputs.valueAt(i);
            if (input->isActive() && input->getModuleHandle() == mPrimaryModuleHandle) return false;
        }
        return true;
    }

    void releaseJack() {
        for (size_t i = 0; i < mOutputs.size(); ++i) {
            const auto output = mOutputs.valueAt(i);
            if (!isJackOutput(output)) continue;
            PortHandleVector clients;
            for (const auto& client : output->getClientIterable()) clients.push_back(client->portId());
            if (!clients.empty()) mpClientInterface->invalidateTracks(clients);
            forceReleaseDirectOutput(output->mIoHandle);
            return; // The jack profile allows only one open output.
        }
    }
};

} // namespace

// Match AudioPolicyService's default factory for both AIDL and XML policy.
extern "C" AudioPolicyInterface* createAudioPolicyManager(AudioPolicyClientInterface* client) {
    media::AudioPolicyConfig hal;
    const bool fromHal = client->getAudioPolicyConfig(&hal) == OK;
    auto config = fromHal ? AudioPolicyConfig::loadFromApmAidlConfigWithFallback(hal)
                          : AudioPolicyConfig::loadFromApmXmlConfigWithFallback();
    const auto& suffix = config->getEngineLibraryNameSuffix();
    auto engine = fromHal ? loadApmEngineLibraryAndCreateEngine(suffix, hal.engineConfig)
                          : loadApmEngineLibraryAndCreateEngine(suffix);
    auto policy = std::make_unique<JackPolicy>(config, std::move(engine), client);
    return policy->initialize() == OK ? policy.release() : nullptr;
}

extern "C" void destroyAudioPolicyManager(AudioPolicyInterface* policy) {
    delete policy;
}

} // namespace android
