#include "cast/cast_engine.h"
#include "cast/test_peer.h"
#include "cast/test_rig.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using speaker_menu::Check;
using speaker_menu::Status;

// The engine against a real sendspin-cpp player on the loopback interface: a speaker that goes
// away and comes back, across a restart of the app too, and one that has to be paired.
class CastEngineReturnTest : public QObject {
    Q_OBJECT

private slots:
private slots:
    void init() {
        this->app_dir_ = std::make_unique<QTemporaryDir>();
        this->speaker_dir_ = std::make_unique<QTemporaryDir>();
        this->port_ = free_port();
    }

    void whatYouAddedStaysWhenItGoesAwayAndComesBackByItself() {
        auto peer = std::make_unique<Peer>(this->speaker_dir_->path(), this->port_, true);
        const QString id = peer->id();
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(id) != nullptr);
        rig.engine->add(id);
        QTRY_COMPARE(rig.check(id), Check::FILLED);

        peer.reset();
        QTRY_COMPARE(rig.status(id), Status::UNAVAILABLE);
        QCOMPARE(rig.check(id), Check::GREY);
        QVERIFY(rig.row(id)->row.warning);
        QCOMPARE(rig.row(id)->name, QStringLiteral("Kitchen"));

        // The same speaker, back on the network: the library dials it and the app moves it in
        peer = std::make_unique<Peer>(this->speaker_dir_->path(), this->port_, true);
        QCOMPARE(peer->id(), id);
        QTRY_COMPARE_WITH_TIMEOUT(rig.check(id), Check::FILLED, 30000);
        QCOMPARE(rig.status(id), Status::NONE);
    }

    // Another device under an added speaker's address is not let into the group unasked
    void anUnknownDeviceInAnAddedSpeakersPlaceShowsIdentityChangedUntilAccepted() {
        auto kitchen = std::make_unique<Peer>(this->speaker_dir_->path(), this->port_, true);
        const QString id = kitchen->id();
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(id) != nullptr);
        rig.engine->add(id);
        QTRY_COMPARE(rig.check(id), Check::FILLED);
        kitchen.reset();
        QTRY_COMPARE(rig.status(id), Status::UNAVAILABLE);

        const QTemporaryDir other_dir;
        Peer impostor(other_dir.path(), this->port_, true);
        QVERIFY(impostor.id() != id);
        QTRY_COMPARE_WITH_TIMEOUT(rig.status(impostor.id()), Status::IDENTITY_CHANGED, 30000);
        // One row for the two, grey: it is not approved and does not play
        QVERIFY(rig.row(id) == nullptr);
        QCOMPARE(rig.check(impostor.id()), Check::GREY);
        QVERIFY(rig.row(impostor.id())->row.warning);
        QTest::qWait(600);
        QCOMPARE(rig.status(impostor.id()), Status::IDENTITY_CHANGED);

        rig.engine->add(impostor.id());
        QTRY_COMPARE(rig.check(impostor.id()), Check::FILLED);
        QCOMPARE(rig.status(impostor.id()), Status::NONE);
        QVERIFY(rig.row(id) == nullptr);
    }

    // Added while it was away, it is paired when it connects, as one added while connected is
    void anAddedSpeakerThatNeedsPairingIsPairedWhenItConnectsLater() {
        auto peer = std::make_unique<Peer>(this->speaker_dir_->path(), this->port_, false);
        const QString id = peer->id();
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QSignalSpy code_needed(rig.engine.get(), &CastEngine::pairingCodeNeeded);
        QTRY_COMPARE(rig.status(id), Status::NEEDS_PAIRING);
        rig.engine->add(id);
        QTRY_COMPARE(code_needed.count(), 1);
        // Asked once per connection, not on every look at it
        QTest::qWait(700);
        QCOMPARE(code_needed.count(), 1);

        peer.reset();
        QTRY_COMPARE(rig.status(id), Status::UNAVAILABLE);
        peer = std::make_unique<Peer>(this->speaker_dir_->path(), this->port_, false);
        QTRY_COMPARE_WITH_TIMEOUT(code_needed.count(), 2, 30000);
        QCOMPARE(code_needed.last().at(0).toString(), id);
    }

    void theAddedSpeakersAndTheVolumeAreKeptAcrossRestarts() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        {
            Rig rig(this->app_dir_->path(), this->port_);
            QVERIFY(rig.engine->start(0, false));
            QTRY_VERIFY(rig.row(peer.id()) != nullptr);
            rig.engine->add(peer.id());
            QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);
            QTRY_VERIFY(rig.engine->feed().input() != nullptr);
            rig.engine->setGroupVolume(30);
            QTRY_COMPARE(peer.volume, 30);
            // Changed at the speaker: the stored value is applied to the next group
            peer.volume = -1;
        }
        Rig rig(this->app_dir_->path(), this->port_);
        QCOMPARE(rig.engine->group_volume(), 30);
        // Listed before it is found again, by the name it had
        QVERIFY(rig.row(peer.id()) != nullptr);
        QVERIFY(rig.row(peer.id())->in_group);
        QCOMPARE(rig.row(peer.id())->name, QStringLiteral("Kitchen"));

        QVERIFY(rig.engine->start(0, false));
        QTRY_COMPARE_WITH_TIMEOUT(rig.check(peer.id()), Check::FILLED, 30000);
        QTRY_COMPARE(peer.volume, 30);
    }

    void aSpeakerThatNeedsPairingIsPairedWhenAddedAndForgottenAgain() {
        Peer peer(this->speaker_dir_->path(), this->port_, false);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        QTRY_COMPARE(rig.status(peer.id()), Status::NEEDS_PAIRING);
        QVERIFY(rig.row(peer.id())->can_pair);
        QVERIFY(!rig.row(peer.id())->paired);

        QSignalSpy code_needed(rig.engine.get(), &CastEngine::pairingCodeNeeded);
        QSignalSpy finished(rig.engine.get(), &CastEngine::pairingFinished);
        rig.engine->add(peer.id());
        QTRY_COMPARE(code_needed.count(), 1);
        QCOMPARE(code_needed.first().at(0).toString(), peer.id());
        QTRY_VERIFY(!peer.pairing_code.isEmpty());
        QVERIFY(rig.engine->submitPairingCode(peer.id(), peer.pairing_code));

        QTRY_COMPARE(finished.count(), 1);
        QCOMPARE(finished.first().at(1).value<sendspin::server::PairingResult>(),
                 sendspin::server::PairingResult::PAIRED);
        QTRY_COMPARE_WITH_TIMEOUT(rig.check(peer.id()), Check::FILLED, 30000);
        QVERIFY(rig.row(peer.id())->paired);

        rig.engine->forget(peer.id());
        QTRY_VERIFY(rig.row(peer.id()) != nullptr && !rig.row(peer.id())->paired);
        QVERIFY(!rig.row(peer.id())->in_group);
    }

private:
    std::unique_ptr<QTemporaryDir> app_dir_;
    std::unique_ptr<QTemporaryDir> speaker_dir_;
    uint16_t port_{0};
};

QTEST_GUILESS_MAIN(CastEngineReturnTest)
#include "cast_engine_return_test.moc"
