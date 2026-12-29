#pragma once

#include "audio/sendspin_output.h"
#include "cast/cast_engine.h"
#include "cast/test_peer.h"

#include <QElapsedTimer>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTest>

#include <algorithm>
#include <cmath>
#include <ctime>
#include <memory>
#include <numbers>
#include <vector>

// For the cast engine's tests: no part of the app

inline int64_t raw_now_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (static_cast<int64_t>(ts.tv_sec) * 1'000'000'000) + ts.tv_nsec;
}

/// The app's side of a test: the engine with a speaker to dial, and no PipeWire or mDNS
struct Rig {
    explicit Rig(const QString& dir, uint16_t speaker_port, uint16_t second_port = 0) : dir(dir) {
        QSettings settings(dir + "/cast.ini", QSettings::IniFormat);
        QStringList urls{QStringLiteral("ws://127.0.0.1:%1/sendspin").arg(speaker_port)};
        if (second_port != 0) {
            urls << QStringLiteral("ws://127.0.0.1:%1/sendspin").arg(second_port);
        }
        settings.setValue("speaker_urls", urls);
        settings.sync();
        this->engine = std::make_unique<CastEngine>(dir.toStdString(), this->output);
    }

    /// nullptr while it isn't listed
    const SpeakerRow* row(const QString& id) const {
        for (const SpeakerRow& row : this->engine->speakers()->rows()) {
            if (row.id == id) {
                return &row;
            }
        }
        return nullptr;
    }

    speaker_menu::Check check(const QString& id) const {
        const SpeakerRow* row = this->row(id);
        return row != nullptr ? row->row.check : speaker_menu::Check::NONE;
    }

    speaker_menu::Status status(const QString& id) const {
        const SpeakerRow* row = this->row(id);
        return row != nullptr ? row->row.status : speaker_menu::Status::NONE;
    }

    /// Adds them all once they are listed
    /// @return whether they are in the group and it takes sound
    bool join(const QStringList& ids) {
        const auto all = [&ids](auto ready) {
            return QTest::qWaitFor([&] { return std::ranges::all_of(ids, ready); });
        };
        if (!all([this](const QString& id) { return this->row(id) != nullptr; })) {
            return false;
        }
        for (const QString& id : ids) {
            this->engine->add(id);
        }
        return all([this](const QString& id) {
                   return this->check(id) == speaker_menu::Check::FILLED;
               }) &&
               QTest::qWaitFor([this] { return this->engine->feed().input() != nullptr; });
    }

    /// Plays to the Sendspin output for ms, in real time as the graph would: a tone, or silence
    /// @return the frames it played, which is fewer than ms of them where the machine held it up
    uint64_t play(int ms, bool tone = true) {
        constexpr uint32_t BLOCK = 480;
        constexpr uint64_t MAX_LATE =
            CastEngine::WRITE_JITTER_US * SendspinOutput::RATE / 1'000'000;
        std::vector<float> samples(BLOCK * SendspinOutput::CHANNELS, 0.0F);
        QElapsedTimer clock;
        clock.start();
        uint64_t sent = 0;
        uint64_t played = 0;
        while (clock.elapsed() < ms) {
            QTest::qWait(5);
            const uint64_t due =
                static_cast<uint64_t>(clock.elapsed()) * SendspinOutput::RATE / 1000;
            // A graph loses the cycles a stall costs it, it does not hand them over late in one
            // go: the input refuses most of such a burst. So a wait that overran is skipped.
            while (sent + MAX_LATE < due) {
                sent += BLOCK;
            }
            for (; sent + BLOCK <= due; sent += BLOCK) {
                if (tone) {
                    for (uint32_t i = 0; i < BLOCK; i++) {
                        const double phase = 2.0 * std::numbers::pi * 440.0 *
                                             static_cast<double>(this->frame++) /
                                             SendspinOutput::RATE;
                        samples[2 * i] = samples[(2 * i) + 1] =
                            static_cast<float>(0.25 * std::sin(phase));
                    }
                }
                this->engine->feed().take(
                    {samples.data(), BLOCK, SendspinOutput::RATE, raw_now_ns(), !tone});
                played += BLOCK;
            }
        }
        return played;
    }

    QString dir;
    SendspinOutput output;
    std::unique_ptr<CastEngine> engine;
    uint64_t frame{0};
};

/// A home for the app's data and one for each of two speakers that are paired with it, made once
/// for the cases that share them: adding a speaker paired just now, or never, takes the engine
/// 2 s before it moves it
class PairedHomes {
public:
    /// @return whether both were paired
    bool make() {
        Rig rig(this->app(), free_port());
        if (!rig.engine->start(0, false)) {
            return false;
        }
        for (const QString& dir : {this->kitchen(), this->bedroom()}) {
            Peer peer(dir, free_port(), false);
            const QString id = peer.id();
            peer.dial(rig.engine->port());
            if (!QTest::qWaitFor([&] { return rig.row(id) != nullptr; }) ||
                !rig.engine->submitPairingToken(id, peer.token()) ||
                !QTest::qWaitFor([&] { return rig.row(id) != nullptr && rig.row(id)->paired; })) {
                return false;
            }
        }
        return true;
    }

    /// Forgets what the app was set to, not whom it is paired with
    void reset_settings() const {
        QSettings(this->app() + "/cast.ini", QSettings::IniFormat).clear();
    }

    QString app() const {
        return this->app_.path();
    }
    QString kitchen() const {
        return this->kitchen_.path();
    }
    QString bedroom() const {
        return this->bedroom_.path();
    }

private:
    QTemporaryDir app_;
    QTemporaryDir kitchen_;
    QTemporaryDir bedroom_;
};
