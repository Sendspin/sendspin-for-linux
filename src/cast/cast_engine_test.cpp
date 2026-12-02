#include "cast/cast_engine.h"

#include "cast/test_peer.h"
#include "cast/test_rig.h"

#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using speaker_menu::Check;
using speaker_menu::Status;

// The engine against a real sendspin-cpp player on the loopback interface: what is listed, and
// what adding and removing does. Its other tests are cast_engine_*_test.cpp, apart so that
// ctest runs them side by side.
class CastEngineTest : public QObject {
    Q_OBJECT

private slots:
private slots:
    void init() {
        this->app_dir_ = std::make_unique<QTemporaryDir>();
        this->speaker_dir_ = std::make_unique<QTemporaryDir>();
        this->port_ = free_port();
    }

    // Our server must not take our own client's one connection
    void browsingLeavesThisAppsOwnClientAlone() {
        const QList<QHostAddress> own{QHostAddress("192.0.2.7"), QHostAddress("fe80::1%eth0")};
        sendspin::server::DiscoveredClient found;
        found.port = 8928;
        found.addresses = {"192.0.2.7"};
        QVERIFY(is_own_client(found, 8928, own));
        found.addresses = {"203.0.113.9", "fe80::1%wlan0"};
        QVERIFY(is_own_client(found, 8928, own));

        // Another machine's client on the same port, and another client on this machine
        found.addresses = {"192.0.2.8"};
        QVERIFY(!is_own_client(found, 8928, own));
        found.addresses = {"192.0.2.7"};
        QVERIFY(!is_own_client(found, 8930, own));
        // No client of our own
        QVERIFY(!is_own_client(found, 0, own));
    }

    // Nothing plays on a speaker the user didn't add
    void aSpeakerThatIsFoundIsListedAndWaitsOutOfTheGroup() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        QVERIFY(peer.started);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));

        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        QCOMPARE(rig.row(peer.id())->name, QStringLiteral("Kitchen"));
        QCOMPARE(rig.check(peer.id()), Check::EMPTY);
        QCOMPARE(rig.status(peer.id()), Status::NONE);
        QVERIFY(!rig.row(peer.id())->in_group);

        rig.play(500);
        QCOMPARE(peer.streams_started, 0);
        QCOMPARE(peer.loud_samples.load(), 0U);
        QVERIFY(!rig.engine->playing());
    }

    void addingASpeakerPutsItInTheGroupAndRemovingTakesItOut() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);

        rig.engine->add(peer.id());
        QVERIFY(rig.row(peer.id())->in_group);
        QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);
        QTRY_VERIFY(rig.engine->feed().input() != nullptr);
        // The speaker buffer is the library's
        QVERIFY(rig.engine->feed().input()->latency_us() > 0);
        // It admits nothing until the server has attached it to the group
        QTRY_COMPARE(rig.engine->feed().input()->state(), sendspin::server::InputState::OPEN);

        // All of what played went to the group. How much that is depends on the machine.
        const uint64_t played = rig.play(500);
        QVERIFY(played > 0);
        QVERIFY(rig.engine->playing());
        QCOMPARE(rig.engine->feed().written_frames(), played);
        QCOMPARE(rig.engine->feed().dropped_frames(), 0U);

        rig.engine->remove(peer.id());
        QCOMPARE(rig.check(peer.id()), Check::EMPTY);
        // The input is held only while a speaker is added
        QVERIFY(rig.engine->feed().input() == nullptr);
        QVERIFY(rig.play(300) > 0);
        QCOMPARE(rig.engine->feed().written_frames(), played);
        QVERIFY(!rig.engine->playing());
    }

    // The move asked for first lands after the second choice and must not undo it
    void aQuickRemoveAndAddAgainLeavesTheSpeakerAdded() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        rig.engine->add(peer.id());
        QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);

        rig.engine->remove(peer.id());
        rig.engine->add(peer.id());
        QTest::qWait(1000);
        QVERIFY(rig.row(peer.id())->in_group);
        QTRY_COMPARE(rig.check(peer.id()), Check::FILLED);
        QTest::qWait(1000);
        QVERIFY(rig.row(peer.id())->in_group);
    }

    void aQuickAddAndRemoveAgainLeavesTheSpeakerOut() {
        Peer peer(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);

        rig.engine->add(peer.id());
        rig.engine->remove(peer.id());
        QTest::qWait(1000);
        QVERIFY(!rig.row(peer.id())->in_group);
        // Its approval, which was the tick, is taken back and it stays out
        QTest::qWait(3000);
        QVERIFY(!rig.row(peer.id())->in_group);
        QCOMPARE(rig.check(peer.id()), Check::EMPTY);
        QVERIFY(rig.engine->feed().input() == nullptr);
    }

    // Paired, so adding it moves it at once, with no approval first. The group it leaves is
    // reported before the one it joins, and neither is the speaker's own doing.
    void aQuickAddAndRemoveOfAPairedSpeakerBesideAnotherLeavesItOut() {
        QTemporaryDir second_dir;
        const uint16_t second_port = free_port();
        Peer first(this->speaker_dir_->path(), this->port_, true);
        Peer second(second_dir.path(), second_port, false, "Bedroom");
        Rig rig(this->app_dir_->path(), this->port_, second_port);
        QVERIFY(rig.engine->start(0, false));
        QTRY_VERIFY(rig.row(first.id()) != nullptr);
        QTRY_VERIFY(rig.row(second.id()) != nullptr);
        // The group outlives the second speaker's leaving
        rig.engine->add(first.id());
        QTRY_COMPARE(rig.check(first.id()), Check::FILLED);

        QSignalSpy code_needed(rig.engine.get(), &CastEngine::pairingCodeNeeded);
        rig.engine->add(second.id());
        QTRY_COMPARE(code_needed.count(), 1);
        QTRY_VERIFY(!second.pairing_code.isEmpty());
        QVERIFY(rig.engine->submitPairingCode(second.id(), second.pairing_code));
        QTRY_COMPARE_WITH_TIMEOUT(rig.check(second.id()), Check::FILLED, 30000);
        rig.engine->remove(second.id());
        // It has left, and that step's window is over
        QTest::qWait(1000);

        rig.engine->add(second.id());
        rig.engine->remove(second.id());
        QTest::qWait(3000);
        QVERIFY(!rig.row(second.id())->in_group);
        QCOMPARE(rig.check(second.id()), Check::EMPTY);
        QVERIFY(rig.row(first.id())->in_group);
    }

    // Loop guard 3, whatever way it got to the server
    void thisAppsOwnClientIsNeverListed() {
        Peer own(this->speaker_dir_->path(), this->port_, true);
        Rig rig(this->app_dir_->path(), this->port_);
        rig.engine->set_own_client(this->port_, own.id().toStdString());
        QVERIFY(rig.engine->start(0, false));
        QTest::qWait(1500);
        QCOMPARE(rig.engine->speakers()->rowCount(), 0);
    }

    void settingsThatMakeNoSenseAreLeftOut() {
        {
            QSettings settings(this->app_dir_->path() + "/cast.ini", QSettings::IniFormat);
            settings.setValue("group_volume", "loud");
            settings.beginWriteArray("added");
            for (int i = 0; i < 3; i++) {
                settings.setArrayIndex(i);
                settings.setValue("client_id", i == 2 ? "other" : "same");
                settings.setValue("name", "Kitchen");
            }
            settings.endArray();
        }
        SendspinOutput output;
        CastEngine engine(this->app_dir_->path().toStdString(), output);
        // Not 0, which would silence the speakers when the group is made
        QCOMPARE(engine.group_volume(), 100);
        QCOMPARE(engine.speakers()->rowCount(), 2);

        QSettings settings(this->app_dir_->path() + "/cast.ini", QSettings::IniFormat);
        settings.setValue("group_volume", 250);
        settings.sync();
        CastEngine again(this->app_dir_->path().toStdString(), output);
        QCOMPARE(again.group_volume(), 100);
    }

    void theServerStartsWithoutASystemBus() {
        // Where avahi is reached: with no bus there, discovery can't start at all
        const QByteArray bus = qgetenv("DBUS_SYSTEM_BUS_ADDRESS");
        qputenv("DBUS_SYSTEM_BUS_ADDRESS", "unix:path=/nonexistent");
        const auto restore = qScopeGuard([&bus] {
            if (bus.isNull()) {
                qunsetenv("DBUS_SYSTEM_BUS_ADDRESS");
            } else {
                qputenv("DBUS_SYSTEM_BUS_ADDRESS", bus);
            }
        });

        Rig rig(this->app_dir_->path(), this->port_);
        QVERIFY(rig.engine->start(0, true));
        QVERIFY(rig.engine->port() != 0);
    }

private:
    std::unique_ptr<QTemporaryDir> app_dir_;
    std::unique_ptr<QTemporaryDir> speaker_dir_;
    uint16_t port_{0};
};

QTEST_GUILESS_MAIN(CastEngineTest)
#include "cast_engine_test.moc"
