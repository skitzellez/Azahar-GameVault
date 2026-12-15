// Copyright 2026 Skitzelles - part of Game Vault, https://github.com/skitzellez/xbox-game-vault
// Licensed under GPLv2 or any later version (like Azahar)
// Refer to the license.txt file included.

#pragma once

#include <memory>
#include <string>
#include "audio_core/sink.h"

namespace AudioCore {

/// Sound through XAudio2: the one sound output that works in an Xbox app (Game Vault · Azahar)
class XAudio2Sink final : public Sink {
public:
    explicit XAudio2Sink(std::string device_id);
    ~XAudio2Sink() override;

    unsigned int GetNativeSampleRate() const override;
    void SetCallback(std::function<void(s16*, std::size_t)> cb) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

std::vector<std::string> ListXAudio2SinkDevices();

/// Game Vault (Xbox): the app's own log (written at once), for the sound level lines
extern void (*g_gv_sound_log)(const char*);

} // namespace AudioCore
