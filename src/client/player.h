#pragma once

#include "audio/playback_stream.h"

#include <QObject>

#include <sendspin/client.h>
#include <sendspin/player_role.h>

#include <vector>

/// @brief The client's player role: what the server plays to this PC, written to the playback
/// stream. The player's volume and mute are the stream's in the OS mixer, both ways, by the
/// spec's curve.
class Player : public QObject, private sendspin::PlayerRoleListener {
    Q_OBJECT

public:
    /// @brief Adds the role to client on start(). Before client.start(); client outlives this.
    /// @param formats What is advertised, the preferred one first
    /// @param volume, muted What the player starts at: the library keeps neither and starts at 0
    Player(sendspin::SendspinClient& client,
           std::vector<sendspin::AudioSupportedFormatObject> formats, uint8_t volume, bool muted);

    /// @brief Replaces the formats before start() adds the role to the client
    void set_formats(std::vector<sendspin::AudioSupportedFormatObject> formats);
    /// @brief Registers the player role with the client before client.start()
    void start();

    PlaybackStream& stream() {
        return this->stream_;
    }

    /// @brief The server has a stream open to this PC
    bool streaming() const {
        return this->streaming_;
    }

    /// @brief Signals what changed. Main loop, every tick, outside the library's calls.
    void poll();
    /// @brief The client stopped: closes the stream
    void stop();

signals:
    void streamingChanged(bool streaming);
    /// @brief The server or the OS mixer moved the player's volume or mute: what to keep
    void volumeChanged(int volume, bool muted);

private:
    size_t on_audio_output(std::span<const uint8_t> pcm, const sendspin::AudioFormat& format,
                           uint32_t timeout_ms) override;
    void on_stream_start() override;
    void on_stream_end() override;
    void on_volume_changed(uint8_t volume) override;
    void on_mute_changed(bool muted) override;

    sendspin::SendspinClient& client_;
    std::vector<sendspin::AudioSupportedFormatObject> formats_;
    sendspin::PlayerRole* role_{nullptr};
    PlaybackStream stream_;
    bool started_{false};    ///< written in the library's callbacks
    bool streaming_{false};  ///< what was last signalled
    uint8_t volume_;         ///< what was last signalled
    bool muted_;             ///< what was last signalled
};
