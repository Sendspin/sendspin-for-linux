#include "cast/cast_engine.h"
#include "cast/test_peer.h"
#include "cast/test_rig.h"

#include <QTemporaryDir>
#include <QTest>

#include <chrono>
#include <thread>
#include <vector>

using speaker_menu::Check;
using speaker_menu::Status;

// The engine against a real sendspin-cpp player on the loopback interface: a speaker lost without
// a goodbye, whose place in the group the library keeps for a while.
class CastEngineLossTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        QVERIFY(this->homes_.make());
    }

    void init() {
        this->homes_.reset_settings();
        this->port_ = free_port();
    }

    // The library puts a speaker it lost back into its group by itself, and says so before it says
    // that the speaker is connected
    void aSpeakerThatDropsOutPlaysAgainWhenItIsBack() {
        const QTemporaryDir speaker_dir;
        Peer peer(speaker_dir.path(), free_port(), true);
        Rig rig(this->homes_.app(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        Wire wire(rig.engine->port());
        peer.dial(wire.port());
        QVERIFY(rig.join({peer.id()}));

        wire.cut();
        QTRY_COMPARE(rig.status(peer.id()), Status::UNAVAILABLE);
        QCOMPARE(rig.check(peer.id()), Check::GREY);
        rig.engine->setGroupVolume(30);

        peer.dial(rig.engine->port());
        QTRY_COMPARE_WITH_TIMEOUT(rig.check(peer.id()), Check::FILLED, 10000);
        QCOMPARE(rig.status(peer.id()), Status::NONE);
        QTRY_COMPARE(peer.volume, 30);
    }

    // The server hears of its new connection first: the library reports that one in its place, and
    // only then that the old one is out of the group
    void aSpeakerThatIsBackBeforeItsLossShowsStaysTicked() {
        // Paired: there is no approval whose step would hide a wrong reading
        Peer lost(this->homes_.kitchen(), free_port(), false);
        Peer other(this->homes_.bedroom(), this->port_, false, "Bedroom");
        Rig rig(this->homes_.app(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        Wire wire(rig.engine->port());
        lost.dial(wire.port());
        QVERIFY(rig.join({lost.id(), other.id()}));

        Peer back(this->homes_.kitchen(), free_port(), false);
        QCOMPARE(back.id(), lost.id());
        back.dial(rig.engine->port());
        back.run_alone(std::chrono::seconds(1));
        wire.cut();
        rig.play(1000);
        QVERIFY(rig.row(back.id())->in_group);
        QCOMPARE(rig.check(back.id()), Check::FILLED);
        QVERIFY(back.loud_samples.load() > 0);
    }

    void aSpeakerThatDroppedOutLeavesTheGroupWhenUnticked_data() {
        QTest::addColumn<Unticked>("unticked");
        QTest::newRow("while it is away") << Unticked::AWAY;
        QTest::newRow("before the app hears that it is back") << Unticked::RETURNING;
        QTest::newRow("once it is back") << Unticked::BACK;
    }

    void aSpeakerThatDroppedOutLeavesTheGroupWhenUnticked() {
        QFETCH(const Unticked, unticked);
        // Paired, so there is no approval to take back, and unticking it takes no step but the move
        Peer peer(this->homes_.kitchen(), free_port(), false);
        // The group outlives the choice
        Peer other(this->homes_.bedroom(), this->port_, false, "Bedroom");
        Rig rig(this->homes_.app(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        Wire wire(rig.engine->port());
        peer.dial(wire.port());
        QVERIFY(rig.join({peer.id(), other.id()}));

        wire.cut();
        QTRY_COMPARE(rig.status(peer.id()), Status::UNAVAILABLE);
        if (unticked == Unticked::RETURNING) {
            peer.dial(rig.engine->port());
            peer.run_alone(std::chrono::seconds(1));
        } else if (unticked == Unticked::BACK) {
            peer.dial(rig.engine->port());
            QTRY_COMPARE(rig.status(peer.id()), Status::NONE);
        }
        bool ticked_itself = false;
        const QObject watch;
        QObject::connect(rig.engine->speakers(), &QAbstractItemModel::dataChanged, &watch, [&] {
            const SpeakerRow* row = rig.row(peer.id());
            ticked_itself = ticked_itself || (row != nullptr && row->in_group);
        });
        rig.engine->remove(peer.id());
        if (unticked == Unticked::AWAY) {
            QTRY_VERIFY(rig.row(peer.id()) == nullptr);
            peer.dial(rig.engine->port());
        }
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        this->expect_out(rig, peer, other);
        QVERIFY(!ticked_itself);
    }

    // One the server dials stays listed while it is lost, and what the group reported before the
    // loss still reaches the app
    void aSpeakerUntickedAsItIsLostIsNotTickedAgainByALateReport() {
        const uint16_t speaker_port = free_port();
        Peer peer(this->homes_.kitchen(), speaker_port, false);
        Peer other(this->homes_.bedroom(), free_port(), false, "Bedroom");
        Wire wire(speaker_port);
        Rig rig(this->homes_.app(), wire.port());
        QVERIFY(rig.engine->start(0, false));
        other.dial(rig.engine->port());
        QVERIFY(rig.join({peer.id(), other.id()}));

        // The event loop stands still: the server reports that the group plays, then the loss
        constexpr uint32_t BLOCK = 480;
        const std::vector<float> sound(BLOCK * SendspinOutput::CHANNELS, 0.25F);
        for (int i = 0; i < 20; i++) {
            rig.engine->feed().take(
                {sound.data(), BLOCK, SendspinOutput::RATE, raw_now_ns(), false});
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        wire.cut();
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        rig.engine->remove(peer.id());
        QVERIFY(rig.row(peer.id()) != nullptr);
        this->expect_out(rig, peer, other);
    }

    // The old one is unticked with that, and its place in the group is not kept for it
    void aSpeakerWhoseNewIdentityWasAcceptedStaysOutWhenItIsBack() {
        const QTemporaryDir new_dir;
        Peer old(this->homes_.kitchen(), free_port(), false);
        Peer other(this->homes_.bedroom(), this->port_, false, "Bedroom");
        Rig rig(this->homes_.app(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        Wire wire(rig.engine->port());
        old.dial(wire.port());
        QVERIFY(rig.join({old.id(), other.id()}));

        wire.cut();
        QTRY_COMPARE(rig.status(old.id()), Status::UNAVAILABLE);
        Peer replacement(new_dir.path(), free_port(), true);
        replacement.dial(rig.engine->port());
        QTRY_COMPARE(rig.status(replacement.id()), Status::IDENTITY_CHANGED);
        rig.engine->add(replacement.id());
        QTRY_COMPARE(rig.check(replacement.id()), Check::FILLED);

        old.dial(rig.engine->port());
        QTRY_VERIFY(rig.row(old.id()) != nullptr);
        QCOMPARE(rig.check(replacement.id()), Check::FILLED);
        this->expect_out(rig, old, other);
        QCOMPARE(old.streams_started, 0);
    }

    // The person at the speaker chose, which the library putting it back into its group is not
    void aSpeakersSwitchButtonTicksAndUnticksItAlsoAfterItDroppedOut() {
        // Paired: unticked it has its buttons
        Peer peer(this->homes_.kitchen(), free_port(), false);
        Peer other(this->homes_.bedroom(), this->port_, false, "Bedroom");
        Rig rig(this->homes_.app(), this->port_);
        QVERIFY(rig.engine->start(0, false));
        Wire wire(rig.engine->port());
        peer.dial(wire.port());
        QVERIFY(rig.join({other.id()}));

        const auto plays_until = [&rig](auto condition) {
            for (int i = 0; i < 50 && !condition(); i++) {
                rig.play(100);
            }
            return condition();
        };

        // It switches to a group that plays
        QVERIFY(plays_until([&] { return other.loud_samples.load() > 0; }));
        QTRY_VERIFY(rig.row(peer.id()) != nullptr);
        QVERIFY(!rig.row(peer.id())->in_group);
        QVERIFY(peer.press_switch());
        QVERIFY(plays_until([&] { return rig.check(peer.id()) == Check::FILLED; }));

        wire.cut();
        QTRY_COMPARE(rig.status(peer.id()), Status::UNAVAILABLE);
        const uint64_t heard = peer.loud_samples.load();
        peer.dial(rig.engine->port());
        peer.run_alone(std::chrono::seconds(1));
        // The app looks at its speakers before it hears that this one is back in the group: it
        // must not begin a move, whose window would hide the next press
        rig.engine->add(peer.id());
        QVERIFY(plays_until([&] {
            return rig.check(peer.id()) == Check::FILLED && peer.loud_samples.load() > heard;
        }));

        QVERIFY(peer.press_switch());
        QVERIFY(plays_until([&] { return rig.check(peer.id()) == Check::EMPTY; }));
        QCOMPARE(rig.check(other.id()), Check::FILLED);
    }

private:
    /// When the user unticks a speaker that dropped out
    enum class Unticked { AWAY, RETURNING, BACK };

    /// It is not ticked and hears nothing of what the other, which is, plays
    static void expect_out(Rig& rig, const Peer& speaker, const Peer& other) {
        // Time for the step that moves out one the library put back into the group
        QTest::qWait(300);
        const uint64_t heard = speaker.loud_samples.load();
        // The group reports that it plays, which must not read as the speaker's own choice
        rig.play(1000);
        QVERIFY(other.loud_samples.load() > 0);
        QCOMPARE(speaker.loud_samples.load(), heard);
        QVERIFY(!rig.row(speaker.id())->in_group);
        QCOMPARE(rig.check(speaker.id()), Check::EMPTY);
        QCOMPARE(rig.check(other.id()), Check::FILLED);
    }

    PairedHomes homes_;
    uint16_t port_{0};
};

QTEST_GUILESS_MAIN(CastEngineLossTest)
#include "cast_engine_loss_test.moc"
