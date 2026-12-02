#include "cast/cast_engine.h"
#include "cast/test_peer.h"
#include "cast/test_rig.h"

#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <cmath>

using speaker_menu::Check;
using speaker_menu::Status;

// The engine against a real sendspin-cpp player on the loopback interface: what its speakers
// play, and at what volume.
class CastEngineStreamTest : public QObject {
    Q_OBJECT

private slots:
private slots:
    void init() {
        this->app_dir_ = std::make_unique<QTemporaryDir>();
        this->speaker_dir_ = std::make_unique<QTemporaryDir>();
        this->port_ = free_port();
    }

    void anAddedSpeakerPlaysThePcsSoundAndRemovingItStopsIt() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        rig.engine->add(peer.id());
        QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);
        QTRY_VERIFY(rig.engine->feed().input() != nullptr);

        rig.play(1500);
        QTRY_VERIFY_WITH_TIMEOUT(peer.loud_samples.load() > 0, 2000);
        QCOMPARE(peer.streams_started, 1);

        rig.engine->remove(peer.id());
        QTRY_COMPARE_WITH_TIMEOUT(peer.streams_ended, 1, 2000);
        // Whatever it heard before, it hears nothing more and no stream opens
        QTRY_COMPARE(rig.check(peer.id()), Check::EMPTY);
        QTest::qWait(700);
        const uint64_t heard = peer.loud_samples.load();
        const int started = peer.streams_started;
        rig.play(700);
        QCOMPARE(peer.loud_samples.load(), heard);
        QCOMPARE(peer.streams_started, started);
        QVERIFY(!rig.engine->playing());
    }

    // The last member's client/leave makes the server stop the group; the feed acknowledges it,
    // and the next sound plays again
    void aStopByTheServerIsAcknowledgedAndSoundPlaysAgain() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        rig.engine->add(peer.id());
        QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);
        QTRY_VERIFY(rig.engine->feed().input() != nullptr);
        rig.play(500);
        QVERIFY(rig.engine->feed().streaming());

        peer.leave();
        // Well inside the 3 s the idle rule would take
        QTRY_VERIFY_WITH_TIMEOUT(!rig.engine->feed().streaming(), 1500);
        QTRY_COMPARE(rig.engine->feed().input()->state(), sendspin::server::InputState::OPEN);

        const uint64_t written = rig.engine->feed().written_frames();
        rig.play(300);
        QVERIFY(rig.engine->feed().streaming());
        QVERIFY(rig.engine->feed().written_frames() > written);
    }

    void idleSilenceEndsTheStreamAndSoundRestartsIt() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        rig.engine->add(peer.id());
        QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);
        QTRY_VERIFY(rig.engine->feed().input() != nullptr);

        rig.play(1000);
        // A short silence keeps the stream
        rig.play(1000, false);
        QVERIFY(rig.engine->feed().streaming());
        QVERIFY(rig.engine->playing());

        rig.play(CastFeed::IDLE_NS / 1'000'000, false);
        QTRY_VERIFY(!rig.engine->feed().streaming());
        QTRY_VERIFY(!rig.engine->playing());
        // The speaker stays in the group, with nothing to play
        QCOMPARE(rig.check(peer.id()), Check::FILLED);

        rig.play(1500);
        QVERIFY(rig.engine->feed().streaming());
        QVERIFY(rig.engine->playing());

        // What the speaker saw of it: two streams, with an end between them
        QCOMPARE(peer.streams_started, 2);
        QVERIFY(peer.streams_ended >= 1);
        QVERIFY(peer.loud_samples.load() > 0);
    }

    void theGroupsVolumeAndMuteReachItsSpeakers() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        rig.engine->add(peer.id());
        QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);
        QTRY_VERIFY(rig.engine->feed().input() != nullptr);
        // Adding a speaker leaves its volume alone until one is set here
        QTest::qWait(300);
        QCOMPARE(peer.volume, -1);

        QSignalSpy changed(rig.engine.get(), &CastEngine::groupVolumeChanged);
        rig.engine->setGroupVolume(40);
        QCOMPARE(changed.count(), 1);
        QTRY_COMPARE(peer.volume, 40);

        rig.engine->setGroupMuted(true);
        QTRY_VERIFY(peer.muted);
        rig.engine->setGroupMuted(false);
        QTRY_VERIFY(!peer.muted);
    }

    void aSpeakerAddedLaterGetsTheStoredVolumeAndMute() {
        {
            QSettings settings(this->app_dir_->path() + "/cast.ini", QSettings::IniFormat);
            settings.setValue("group_volume", 35);
            settings.setValue("group_muted", true);
        }
        QTemporaryDir second_dir;
        const uint16_t second_port = free_port();
        Peer first(this->speaker_dir_->path(), this->port_, true);
        Peer second(second_dir.path(), second_port, true, "Bedroom");
        Rig rig(this->app_dir_->path(), this->port_, second_port);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(first.id()) != nullptr);
        QTRY_VERIFY(rig.row(second.id()) != nullptr);

        rig.engine->add(first.id());
        QTRY_COMPARE(rig.check(first.id()), Check::FILLED);
        QTRY_VERIFY(rig.engine->feed().input() != nullptr);
        QTRY_COMPARE(first.volume, 35);
        QTRY_VERIFY(first.muted);

        // The input is open already: nothing but the speaker joining sends them again
        rig.engine->add(second.id());
        QTRY_COMPARE(rig.check(second.id()), Check::FILLED);
        QTRY_VERIFY(second.muted);
        // The group's volume is its players' average, and the library keeps their distance
        QTRY_VERIFY(second.volume >= 0 && std::abs(first.volume + second.volume - 70) <= 1);
    }

private:
    std::unique_ptr<QTemporaryDir> app_dir_;
    std::unique_ptr<QTemporaryDir> speaker_dir_;
    uint16_t port_{0};
};

QTEST_GUILESS_MAIN(CastEngineStreamTest)
#include "cast_engine_stream_test.moc"
