#include "cast/cast_engine.h"

#include "audio/volume_curve.h"
#include "device_name.h"

#include <QLoggingCategory>
#include <QNetworkInterface>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <utility>

Q_LOGGING_CATEGORY(lc_cast, "sendspin.cast")
// sendspin-server-cpp's own lines
Q_LOGGING_CATEGORY(lc_server_lib, "sendspin.server.lib")

using sendspin::server::ApprovalScope;
using sendspin::server::ClientDisconnect;
using sendspin::server::ClientInfo;
using sendspin::server::CodeFormat;
using sendspin::server::ErrorKind;
using sendspin::server::GroupId;
using sendspin::server::GroupInfo;
using sendspin::server::PairingOptions;
using sendspin::server::PairingResult;
using sendspin::server::PairMethod;
using sendspin::server::SendspinServer;
using sendspin::server::ServerError;
using sendspin::server::StartResult;
using speaker_menu::Connection;
using speaker_menu::Step;

namespace {

constexpr int REFRESH_MS = 250;
/// Slower poll when idle with discovered-only speakers, to notice mDNS expiry
constexpr int IDLE_REFRESH_MS = 2000;
/// How long a step may take to show before it is tried again
constexpr int64_t STEP_NS = 2'000'000'000;
/// A latency change smaller than this isn't worth telling the graph
constexpr int64_t LATENCY_STEP_NS = 1'000'000;
const char* const PLAYER_ROLE = "player@v1";
/// How often its timing is logged while it plays
constexpr int64_t LOCAL_LOG_NS = 5'000'000'000;

/// The clock of CapturedBlock::capture_time_ns
int64_t raw_now_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC_RAW, &ts);
    return (static_cast<int64_t>(ts.tv_sec) * 1'000'000'000) + ts.tv_nsec;
}

QString settings_path(const std::filesystem::path& data_dir) {
    return QString::fromStdString((data_dir / "cast.ini").string());
}

bool contains(const std::vector<std::string>& ids, std::string_view id) {
    return std::ranges::find(ids, id) != ids.end();
}

}  // namespace

/// Runs on the library's dispatch thread: copies each event and queues it to the engine's.
class CastEngine::Listener final : public sendspin::server::ServerListener {
public:
    explicit Listener(CastEngine* engine) : engine_(engine) {}

    void on_client_seen(const ClientInfo& /*client*/) override {
        this->post([](CastEngine& engine) {
            // Browsing works again; the library only logs that
            engine.set_discovery_available_(true);
            engine.refresh_();
        });
    }
    void on_client_connected(const ClientInfo& client) override {
        this->post([client](CastEngine& engine) { engine.on_connected_(client); });
    }
    void on_client_disconnected(const ClientInfo& client,
                                const ClientDisconnect& disconnect) override {
        this->post([client, disconnect](CastEngine& engine) {
            engine.on_disconnected_(client, disconnect);
        });
    }
    void on_approval_needed(const ClientInfo& /*client*/) override {
        this->post([](CastEngine& engine) { engine.refresh_(); });
    }
    void on_pairing_required(const ClientInfo& /*client*/) override {
        this->post([](CastEngine& engine) { engine.refresh_(); });
    }
    void on_credential_mismatch(const ClientInfo& /*client*/) override {
        this->post([](CastEngine& engine) { engine.refresh_(); });
    }
    void on_pairing_pending(const ClientInfo& client, std::string_view message) override {
        this->post(
            [id = QString::fromStdString(client.client_id),
             text = QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size()))](
                CastEngine& engine) { emit engine.pairingPending(id, text); });
    }
    void on_pairing_code_needed(const ClientInfo& client, PairMethod method,
                                CodeFormat format) override {
        this->post([id = QString::fromStdString(client.client_id), method, format](
                       CastEngine& engine) { emit engine.pairingCodeNeeded(id, method, format); });
    }
    void on_pairing_result(const ClientInfo& client, PairingResult result) override {
        this->post(
            [client, result](CastEngine& engine) { engine.on_pairing_result_(client, result); });
    }
    void on_error(const ServerError& error) override {
        this->post([error](CastEngine& engine) { engine.on_error_(error); });
    }
    void on_group_changed(const GroupInfo& group) override {
        this->post([group](CastEngine& engine) { engine.on_group_changed_(group); });
    }

private:
    template <typename Fn>
    void post(Fn fn) {
        CastEngine* engine = this->engine_;
        const uint64_t generation = engine->server_generation_.load();
        // Dropped if the engine's server is gone or restarted by the time it runs
        QMetaObject::invokeMethod(
            engine,
            [engine, generation, fn = std::move(fn)] {
                if (engine->server_ && engine->server_generation_.load() == generation) {
                    fn(*engine);
                }
            },
            Qt::QueuedConnection);
    }

    CastEngine* engine_;
};

bool is_own_client(const sendspin::server::DiscoveredClient& found, uint16_t own_port,
                   const QList<QHostAddress>& own_addresses) {
    if (own_port == 0 || found.port != own_port) {
        return false;
    }
    return std::ranges::any_of(found.addresses, [&own_addresses](const std::string& text) {
        // A link-local address comes with its zone, which the comparison would trip over
        QHostAddress address(QString::fromStdString(text));
        address.setScopeId({});
        return std::ranges::any_of(own_addresses, [&address](QHostAddress own) {
            own.setScopeId({});
            return own == address;
        });
    });
}

/// The library's own discovery, minus this app's client. Called on the discovery thread.
class CastEngine::Discovery final : public sendspin::server::DiscoveryProvider,
                                    private sendspin::server::DiscoverySink {
public:
    Discovery(std::shared_ptr<sendspin::server::DiscoveryProvider> platform, uint16_t own_port)
        : platform_(std::move(platform)), own_port_(own_port) {}

    bool start(const sendspin::server::DiscoveryRequest& request,
               sendspin::server::DiscoverySink& sink) override {
        this->sink_ = &sink;
        return this->platform_->start(request, *this);
    }
    void stop() override {
        this->platform_->stop();
    }

private:
    void on_client_found(const sendspin::server::DiscoveredClient& client) override {
        if (this->own_port_ != 0 && client.port == this->own_port_ &&
            is_own_client(client, this->own_port_, QNetworkInterface::allAddresses())) {
            return;
        }
        this->sink_->on_client_found(client);
    }
    void on_client_lost(const std::string& instance) override {
        this->sink_->on_client_lost(instance);
    }
    void on_unavailable() override {
        this->sink_->on_unavailable();
    }
    void on_available() override {
        this->sink_->on_available();
    }

    std::shared_ptr<sendspin::server::DiscoveryProvider> platform_;
    uint16_t own_port_;
    sendspin::server::DiscoverySink* sink_{nullptr};
};

QString CastEngine::Speaker::key() const {
    return QString::fromStdString(this->client_id.empty() ? this->url : this->client_id);
}

CastEngine::CastEngine(const std::filesystem::path& data_dir, SendspinOutput& output,
                       QObject* parent)
    : QObject(parent),
      output_(output),
      persistence_(data_dir),
      settings_(settings_path(data_dir), QSettings::IniFormat),
      listener_(std::make_unique<Listener>(this)) {
    this->feed_.set_play_along(&this->play_along_);
    this->load_settings_();
    this->publish_rows_();
    this->timer_.setInterval(REFRESH_MS);
    connect(&this->timer_, &QTimer::timeout, this, &CastEngine::refresh_);
}

CastEngine::~CastEngine() {
    this->stop();
}

bool CastEngine::start(uint16_t port, bool discovery) {
    this->stop();

    sendspin::server::ServerConfig config;
    config.name = device_name().toStdString();
    config.listen_port = port;
    config.advertise = discovery;
    config.browse = discovery;
    if (std::shared_ptr<sendspin::server::DiscoveryProvider> platform =
            sendspin::server::platform_discovery();
        discovery && platform) {
        config.discovery = std::make_shared<Discovery>(std::move(platform), this->own_client_port_);
    }
    // The library's info is each dial and connection, every minute for a speaker another server
    // holds: debug here. Follows the category, so QT_LOGGING_RULES turns it up and down too.
    config.log_level = lc_server_lib().isDebugEnabled() ? sendspin::server::LogLevel::INFO
                                                        : sendspin::server::LogLevel::WARN;
    // The library never puts a key, a PSK or a client_id in a line
    config.log = [](sendspin::server::LogLevel level, std::string_view line) {
        const int size = static_cast<int>(line.size());
        if (level == sendspin::server::LogLevel::INFO) {
            qCDebug(lc_server_lib, "%.*s", size, line.data());
        } else {
            qCWarning(lc_server_lib, "%.*s", size, line.data());
        }
    };

    auto server = std::make_unique<SendspinServer>();
    StartResult result = server->start(config, &this->persistence_, this->listener_.get());
    if (result == StartResult::BIND_FAILED && port != 0) {
        qCWarning(lc_cast, "port %u is taken; letting the system pick one", port);
        config.listen_port = 0;
        result = server->start(config, &this->persistence_, this->listener_.get());
    }
    if (result == StartResult::DISCOVERY_FAILED) {
        // mDNS can't even be asked: no system bus, as in a container. Left to its own provider
        // the library runs on without it, and speakers are reached by URL. No browsing, should
        // mDNS turn up later: unfiltered, it would find this app's own client.
        config.discovery.reset();
        config.browse = false;
        result = server->start(config, &this->persistence_, this->listener_.get());
    }
    if (result != StartResult::OK) {
        qCWarning(lc_cast, "the server did not start: %d", static_cast<int>(result));
        return false;
    }
    this->server_ = std::move(server);
    qCInfo(lc_cast, "serving on port %u", this->server_->listen_port());

    // Speakers mDNS can't find
    const QStringList urls = this->settings_.value("speaker_urls").toStringList();
    for (const QString& url : urls) {
        if (!this->server_->connect_url(url.toStdString(), {.retry_until_connected = true})) {
            qCWarning(lc_cast, "not a speaker URL: %s", qUtf8Printable(url));
        }
    }

    this->refresh_();
    return true;
}

void CastEngine::stop() {
    this->timer_.stop();
    this->feed_.set_local(CastFeed::Local::NOTHING);
    this->play_along_.set_active(false);
    this->release_cast_();
    // Joins the dispatch thread, so no callback runs past here
    this->server_.reset();
    this->server_generation_.fetch_add(1);
    for (Speaker& speaker : this->speakers_) {
        speaker.listed = false;
        speaker.facts.connected = false;
        speaker.facts.in_cast = false;
        speaker.cant_play = false;
        speaker.arrived = false;
    }
}

uint16_t CastEngine::port() const {
    return this->server_ ? this->server_->listen_port() : 0;
}

// ==============================================================================
// The user's choices
// ==============================================================================

void CastEngine::add(const QString& id) {
    Speaker* speaker = this->find_(id);
    if (speaker == nullptr || !this->server_) {
        return;
    }
    if (!speaker->presents_as.isEmpty()) {
        // The new identity takes the place of the one it presented itself as
        if (Speaker* old = this->find_(speaker->presents_as)) {
            this->untick_(*old);
        }
        speaker->presents_as.clear();
    }
    this->set_ticked_(*speaker, true);
    speaker->left_as.reset();
    speaker->pairing_asked = false;
    if (!speaker->facts.connected) {
        // Dials for playback, which may take it from another server: the user asked for it
        const bool dialing = speaker->client_id.empty()
                                 ? this->server_->connect_url(speaker->url)
                                 : this->server_->connect(speaker->client_id);
        if (!dialing) {
            qCInfo(lc_cast, "%s can't be dialed now", qUtf8Printable(speaker->name));
        }
    }
    // A step still under way keeps its window: the move it asked for must not be read as the
    // speaker's own when it lands
    this->refresh_();
}

void CastEngine::remove(const QString& id) {
    Speaker* speaker = this->find_(id);
    if (speaker == nullptr || !this->server_) {
        return;
    }
    if (!speaker->presents_as.isEmpty()) {
        // The row stood for the speaker it presents itself as: that one leaves the group
        speaker = this->find_(speaker->presents_as);
        if (speaker == nullptr) {
            return;
        }
    }
    this->untick_(*speaker);
    this->refresh_();
}

void CastEngine::set_plays_groupable(bool groupable) {
    if (this->plays_groupable_ != groupable) {
        this->plays_groupable_ = groupable;
        this->publish_rows_();
    }
}

void CastEngine::setGroupVolume(int volume) {
    volume = std::clamp(volume, 0, static_cast<int>(sendspin::server::MAX_VOLUME));
    if (this->volume_ == volume) {
        return;
    }
    this->volume_ = volume;
    this->settings_.setValue("group_volume", volume);
    if (this->server_ && this->cast_exists_) {
        (void)this->server_->set_group_volume(*this->cast_group_, static_cast<uint32_t>(volume));
    }
    emit this->groupVolumeChanged(volume);
}

void CastEngine::setGroupMuted(bool muted) {
    if (this->muted_ == muted) {
        return;
    }
    this->muted_ = muted;
    this->settings_.setValue("group_muted", muted);
    if (this->server_ && this->cast_exists_) {
        (void)this->server_->set_group_mute(*this->cast_group_, muted);
    }
    emit this->groupMutedChanged(muted);
}

void CastEngine::setLocalInGroup(bool in_group) {
    if (this->local_in_group_ != in_group) {
        this->local_in_group_ = in_group;
        this->refresh_local_();
        emit this->localChanged();
    }
}

void CastEngine::set_local_target(const std::optional<QByteArray>& target) {
    const std::optional<QByteArray> before = this->play_along_.target();
    this->play_along_.set_target(target);
    if (this->play_along_.target() != before) {
        // Another output, another delay
        this->local_late_ = false;
        this->refresh_local_();
        emit this->localChanged();
    }
}

void CastEngine::refresh_local_() {
    // Not refresh_(): the speakers' rows have not changed
    if (this->server_) {
        const int64_t now_ns = raw_now_ns();
        this->update_local_(now_ns);
        // This PC's output may be all there is to poll for
        this->pace_(now_ns);
    }
}

speaker_menu::Output CastEngine::local_output() const {
    speaker_menu::Output output;
    output.is_local = true;
    output.in_group = this->local_in_group_;
    output.is_discovered = this->play_along_.target().has_value();
    output.plays = output.in_group && output.is_discovered && !this->local_late_;
    output.connection = this->local_late_ ? Connection::CANT_PLAY : Connection::CONNECTED;
    return output;
}

bool CastEngine::pair(const QString& id) {
    const Speaker* speaker = this->find_(id);
    if (speaker == nullptr || !this->server_ || speaker->client_id.empty()) {
        return false;
    }
    PairingOptions options;
    if (speaker->offers.dynamic_digits) {
        options = {PairMethod::DYNAMIC_PAIRING_CODE, CodeFormat::DIGITS};
    } else if (speaker->offers.static_pairing_code) {
        options = {PairMethod::STATIC_PAIRING_CODE, {}};
    } else if (speaker->offers.pairing_psk) {
        options = {PairMethod::PAIRING_PSK, {}};
    } else {
        return false;
    }
    return this->server_->begin_pairing(speaker->client_id, options);
}

bool CastEngine::submitPairingCode(const QString& id, const QString& code) {
    return this->server_ &&
           this->server_->submit_pairing_code(id.toStdString(), code.toStdString());
}

bool CastEngine::submitPairingToken(const QString& id, const QString& token) {
    return this->server_ &&
           this->server_->submit_pairing_token(id.toStdString(), token.trimmed().toStdString());
}

void CastEngine::cancelPairing(const QString& id) {
    if (this->server_) {
        this->server_->cancel_pairing(id.toStdString());
    }
}

void CastEngine::forget(const QString& id) {
    if (!this->server_) {
        return;
    }
    (void)this->server_->unpair(id.toStdString());
    this->remove(id);
}

// ==============================================================================
// The library's events
// ==============================================================================

void CastEngine::on_connected_(const ClientInfo& info) {
    this->sync_clients_();
    if (Speaker* speaker = this->find_client_(info.client_id)) {
        speaker->left_as.reset();
        speaker->arrived = true;
        speaker->facts.in_cast = contains(this->cast_members_, info.client_id);
        if (speaker->facts.in_cast) {
            qCInfo(lc_cast, "%s is back in the group", qUtf8Printable(speaker->name));
        }
    }
    this->refresh_();
}

void CastEngine::on_disconnected_(const ClientInfo& info, const ClientDisconnect& disconnect) {
    std::erase(this->cast_members_, info.client_id);
    if (Speaker* speaker = this->find_client_(info.client_id)) {
        // Only the group's: the rest connect and are refused each minute another server has them
        if (speaker->facts.in_cast) {
            qCInfo(lc_cast, "%s left the group: disconnected", qUtf8Printable(speaker->name));
        }
        speaker->left_as = speaker_menu::after_disconnect(disconnect);
        speaker->arrived = false;
        speaker->facts.in_cast = false;
        speaker->busy_until_ns = 0;
        speaker->cant_play = false;
        speaker->pairing_asked = false;
        // A speaker reached by its URL can't announce that it's back, and the library stops
        // dialing one that said goodbye. Gone for a while is not a wish to be left alone.
        if (speaker->left_as == Connection::UNAVAILABLE &&
            this->settings_.value("speaker_urls")
                .toStringList()
                .contains(QString::fromStdString(speaker->url))) {
            (void)this->server_->connect_url(speaker->url, {.retry_until_connected = true});
        }
    }
    this->refresh_();
}

void CastEngine::on_error_(const ServerError& error) {
    if (error.kind == ErrorKind::DISCOVERY_UNAVAILABLE) {
        this->set_discovery_available_(false);
    }
    const std::optional<Connection> connection = speaker_menu::after_error(error);
    if (connection) {
        this->sync_clients_();
        const auto it = std::ranges::find_if(this->speakers_, [&error](const Speaker& speaker) {
            return error.client_id.empty() ? !error.url.empty() && speaker.url == error.url
                                           : speaker.client_id == error.client_id;
        });
        if (it != this->speakers_.end()) {
            if (*connection == Connection::CANT_PLAY) {
                it->cant_play = true;
            } else {
                it->left_as = connection;
            }
        }
    }
    this->refresh_();
}

void CastEngine::on_group_changed_(const GroupInfo& group) {
    if (this->cast_group_ != group.id) {
        this->refresh_();
        return;
    }
    // Kept for on_connected_(): a speaker the library puts back into the group is reported in it
    // before it is connected, when clients() does not list it yet
    this->cast_members_ = group.client_ids;
    const int64_t now_ns = raw_now_ns();
    for (Speaker& speaker : this->speakers_) {
        const bool member = contains(group.client_ids, speaker.client_id);
        if (!speaker.arrived || member == speaker.facts.in_cast) {
            continue;
        }
        const bool ours = now_ns < speaker.busy_until_ns;
        speaker.busy_until_ns = 0;
        speaker.facts.in_cast = member;
        // The speaker's own `switch` button took it into or out of the cast group: the person
        // at the speaker chose. A speaker that went away was taken out of its group before.
        const bool by_itself = !ours && speaker.facts.ticked != member;
        qCInfo(lc_cast, "%s %s the group%s", qUtf8Printable(speaker.name),
               member ? "joined" : "left", by_itself ? " by itself" : "");
        if (by_itself) {
            this->set_ticked_(speaker, member);
        }
    }
    this->refresh_();
}

void CastEngine::on_pairing_result_(const ClientInfo& info, PairingResult result) {
    if (result == PairingResult::PAIRED) {
        if (Speaker* speaker = this->find_client_(info.client_id)) {
            // It is activated again as a paired client; its move waits for that
            speaker->busy_until_ns = raw_now_ns() + STEP_NS;
        }
    }
    emit this->pairingFinished(QString::fromStdString(info.client_id), result);
    this->refresh_();
}

// ==============================================================================
// Keeping the server as the choices say
// ==============================================================================

void CastEngine::refresh_() {
    if (!this->server_) {
        this->publish_rows_();
        return;
    }
    const int64_t now_ns = raw_now_ns();
    this->sync_clients_();

    const std::vector<GroupInfo> groups = this->server_->groups();
    const bool exists =
        this->cast_group_ && std::ranges::any_of(groups, [this](const GroupInfo& group) {
            return group.id == *this->cast_group_;
        });
    if (this->cast_group_ && !exists && (this->cast_exists_ || now_ns >= this->cast_deadline_ns_)) {
        // The server dropped it, or never made it
        this->release_cast_();
    }
    this->cast_exists_ = this->cast_group_ && exists;

    this->detect_identity_changes_();
    this->take_steps_(now_ns);
    this->update_input_(now_ns);
    this->update_local_(now_ns);
    if (now_ns < this->levels_until_ns_) {
        this->send_group_levels_();
    }
    this->publish_rows_();
    this->pace_(now_ns);
}

/// The timer is for what no event reports: sound that starts and stops, a step's window, a
/// found speaker that went away. With none of those to wait for it stops.
void CastEngine::pace_(int64_t now_ns) {
    const bool active = this->cast_group_.has_value() || this->feed_.input() != nullptr ||
                        this->local_plays_ || now_ns < this->cast_deadline_ns_ ||
                        now_ns < this->levels_until_ns_ ||
                        std::ranges::any_of(
                            this->speakers_,
                            [now_ns](const Speaker& speaker) {
                                return speaker.facts.ticked || now_ns < speaker.busy_until_ns;
                            });
    const bool any_listed =
        std::ranges::any_of(this->speakers_, [](const Speaker& speaker) { return speaker.listed; });
    if (active) {
        if (!this->timer_.isActive() || this->timer_.interval() != REFRESH_MS) {
            this->timer_.start(REFRESH_MS);
        }
    } else if (any_listed) {
        if (!this->timer_.isActive() || this->timer_.interval() != IDLE_REFRESH_MS) {
            this->timer_.start(IDLE_REFRESH_MS);
        }
    } else {
        this->timer_.stop();
    }
}

void CastEngine::sync_clients_() {
    for (Speaker& speaker : this->speakers_) {
        speaker.listed = false;
        speaker.facts.connected = false;
    }
    for (const ClientInfo& info : this->server_->clients()) {
        // Never our own client, however it got here
        if (!this->own_client_id_.empty() && info.client_id == this->own_client_id_) {
            continue;
        }
        Speaker& speaker = this->speaker_for_(info);
        speaker.listed = true;
        if (!info.name.empty()) {
            speaker.name = QString::fromStdString(info.name);
        }
        if (!info.url.empty()) {
            speaker.url = info.url;
        }
        if (info.client_id.empty()) {
            continue;
        }
        speaker.facts.connected = info.connected;
        speaker.facts.paired = info.paired;
        speaker.facts.approved = info.approval.has_value();
        speaker.facts.unpaired_access = info.unpaired_access;
        speaker.facts.credential_mismatch = info.credential_mismatch;
        speaker.offers = info.pairing_offers;
        speaker.can_pair = info.pairing_offers != sendspin::server::PairingOffers{};
        speaker.has_player = contains(info.roles, PLAYER_ROLE);
    }
    // in_cast is not touched: clients() is ahead of the events, and a group event still on its way
    // would then look like the speaker's own `switch`

    // The library sets a group's volume and mute on the players active in it at that moment,
    // and does not say when one that joins has become so: they are sent again for a while
    for (Speaker& speaker : this->speakers_) {
        const bool plays = speaker.facts.connected && speaker.facts.in_cast && speaker.has_player;
        if (plays && !speaker.plays) {
            this->levels_until_ns_ = raw_now_ns() + STEP_NS;
        }
        speaker.plays = plays;
    }
}

void CastEngine::send_group_levels_() {
    if (!this->cast_group_) {
        return;
    }
    if (this->volume_) {
        (void)this->server_->set_group_volume(*this->cast_group_,
                                              static_cast<uint32_t>(*this->volume_));
    }
    if (this->muted_) {
        (void)this->server_->set_group_mute(*this->cast_group_, true);
    }
}

void CastEngine::detect_identity_changes_() {
    for (Speaker& speaker : this->speakers_) {
        speaker.presents_as.clear();
        const speaker_menu::Facts& facts = speaker.facts;
        if (!facts.connected || facts.ticked || facts.paired || facts.approved) {
            continue;
        }
        // A client_id the app hasn't seen, under an added speaker's name or URL
        const auto it = std::ranges::find_if(this->speakers_, [&speaker](const Speaker& added) {
            return added.facts.ticked && !added.facts.connected &&
                   ((!added.url.empty() && added.url == speaker.url) ||
                    (!added.name.isEmpty() && added.name == speaker.name));
        });
        if (it != this->speakers_.end()) {
            speaker.presents_as = it->key();
        }
    }
}

void CastEngine::take_steps_(int64_t now_ns) {
    const std::optional<GroupId> lobby = this->server_->default_group();
    for (Speaker& speaker : this->speakers_) {
        if (speaker.client_id.empty() || now_ns < speaker.busy_until_ns) {
            continue;
        }
        // clients() is ahead: the library may have put it back into the cast group already
        if (speaker.facts.connected && !speaker.arrived) {
            continue;
        }
        bool taken = true;
        switch (speaker_menu::next_step(speaker.facts)) {
            case Step::APPROVE:
                // Never the source role
                taken = this->server_->approve(speaker.client_id, ApprovalScope::PLAYBACK);
                break;
            case Step::MOVE_TO_CAST:
                if (!this->cast_group_) {
                    this->cast_group_ =
                        this->server_->create_group(device_name().toStdString(), speaker.client_id);
                    this->cast_deadline_ns_ = now_ns + STEP_NS;
                    taken = this->cast_group_.has_value();
                } else if (this->cast_exists_) {
                    taken = this->server_->move_client(speaker.client_id, *this->cast_group_);
                } else {
                    // The group is on its way; the others follow its first member
                    taken = false;
                }
                break;
            case Step::MOVE_TO_LOBBY:
                taken = lobby && this->server_->move_client(speaker.client_id, *lobby);
                break;
            case Step::REVOKE:
                taken = this->server_->revoke_approval(speaker.client_id);
                break;
            case Step::PAIR:
                // No busy window: the pairing takes as long as the user does
                taken = false;
                if (!speaker.pairing_asked) {
                    speaker.pairing_asked = true;
                    (void)this->pair(speaker.key());
                }
                break;
            case Step::NONE:
                taken = false;
                break;
        }
        if (taken) {
            speaker.busy_until_ns = now_ns + STEP_NS;
        }
    }
}

void CastEngine::update_input_(int64_t now_ns) {
    const bool any_added = std::ranges::any_of(
        this->speakers_, [](const Speaker& speaker) { return speaker.facts.ticked; });
    if (!any_added) {
        // The group goes with its last member and its input
        this->release_cast_();
    } else if (this->feed_.poll(now_ns) == CastFeed::State::CLOSED) {
        this->feed_.detach();
    }
    if (this->cast_exists_ && !this->feed_.input()) {
        sendspin::server::InputOptions options;
        options.format = {SendspinOutput::RATE, static_cast<uint8_t>(SendspinOutput::CHANNELS),
                          sendspin::server::SampleFormat::F32};
        options.kind = sendspin::server::InputKind::LIVE;
        options.write_jitter_us = WRITE_JITTER_US;
        sendspin::server::OpenedInput opened =
            this->server_->open_input(*this->cast_group_, options);
        if (opened.result == sendspin::server::OpenInputResult::OK) {
            this->feed_.attach(std::move(opened.input));
            this->send_group_levels_();
        } else {
            qCWarning(lc_cast, "the group's input did not open: %d",
                      static_cast<int>(opened.result));
        }
    }

    // The speaker buffer is the library's; the output reports it as its latency
    const int64_t latency_ns =
        this->feed_.input() ? std::max<int64_t>(this->feed_.input()->latency_us(), 0) * 1000 : 0;
    if (std::abs(latency_ns - this->latency_ns_) >= LATENCY_STEP_NS) {
        this->latency_ns_ = latency_ns;
        this->output_.set_latency(latency_ns);
    }

    const bool speaker_plays = std::ranges::any_of(this->speakers_, [](const Speaker& speaker) {
        return speaker.facts.connected && speaker.facts.in_cast && speaker.has_player;
    });
    const bool playing = speaker_menu::sendspin_plays(
        this->feed_.has_sound(now_ns), speaker_menu::Route::SPEAKERS, speaker_plays, false);
    if (playing != this->playing_) {
        this->playing_ = playing;
        emit this->playingChanged(playing);
    }
}

void CastEngine::update_local_(int64_t now_ns) {
    using Local = CastFeed::Local;
    const bool wanted = this->local_in_group_ && this->play_along_.target().has_value();
    const int64_t delay_ns = this->play_along_.delay_ns();

    Local local = Local::NOTHING;
    if (!wanted || !this->feed_.input()) {
        this->local_late_ = false;
        // With no group to keep time with it plays what is captured as it comes: alone, or
        // until an added speaker is there. Never beside a speaker that plays: that is an echo.
        local = wanted ? Local::DIRECT : Local::NOTHING;
    } else {
        const bool late =
            speaker_menu::local_is_late(delay_ns, this->latency_ns_, this->local_late_);
        if (late && !this->local_late_) {
            qCWarning(lc_cast,
                      "this PC's output can't play along: its delay is %lld ms, the speaker "
                      "buffer %lld ms",
                      static_cast<long long>(delay_ns / 1'000'000),
                      static_cast<long long>(this->latency_ns_ / 1'000'000));
        }
        this->local_late_ = late;
        local = late ? Local::NOTHING : Local::GROUP;
    }

    // Late, its stream stays open and plays nothing: it goes on measuring the delay, so the
    // output is back once that fits, and is not opened and closed to find out
    const bool active =
        (local != Local::NOTHING || this->local_late_) && this->feed_.has_sound(now_ns);
    float gain = 1.0F;
    if (local == Local::GROUP) {
        // The group's volume and mute, like the speakers; alone, the desktop's own is all
        gain =
            this->muted_ ? 0.0F : volume_to_amplitude(static_cast<uint8_t>(this->group_volume()));
    }
    this->play_along_.set_gain(gain);
    this->feed_.set_local(local);
    this->play_along_.set_active(active);

    // Once the stream has run: before that there is no timing to tell
    if (active && delay_ns != 0 && now_ns - this->local_logged_ns_ >= LOCAL_LOG_NS) {
        this->local_logged_ns_ = now_ns;
        const PlayAlong::Stats stats = this->play_along_.stats();
        qCDebug(lc_cast,
                "this PC plays %s: %lld us off, delay %lld ms, buffer %lld ms, resyncs %u, "
                "dropped %u, repeated %u, underruns %u, overflows %u",
                local == Local::GROUP ? "along" : "directly",
                static_cast<long long>(stats.error_ns / 1000),
                static_cast<long long>(delay_ns / 1'000'000),
                static_cast<long long>(this->latency_ns_ / 1'000'000), stats.resyncs, stats.dropped,
                stats.repeated, stats.underruns, stats.overflows);
    }

    const bool plays = wanted && !this->local_late_;
    if (plays != this->local_plays_) {
        this->local_plays_ = plays;
        emit this->localChanged();
    }
}

void CastEngine::release_cast_() {
    this->feed_.detach();
    this->cast_group_.reset();
    this->cast_members_.clear();
    this->cast_exists_ = false;
    for (Speaker& speaker : this->speakers_) {
        speaker.facts.in_cast = false;
    }
}

void CastEngine::publish_rows_() {
    // What you didn't choose leaves once it's gone
    std::erase_if(this->speakers_, [](const Speaker& speaker) {
        return !speaker_menu::is_listed(speaker.facts.ticked, speaker.listed);
    });

    const int added = static_cast<int>(std::ranges::count_if(
        this->speakers_, [](const Speaker& speaker) { return speaker.facts.ticked; }));
    QSet<QString> replaced_keys;
    for (const Speaker& speaker : this->speakers_) {
        if (!speaker.presents_as.isEmpty()) {
            replaced_keys.insert(speaker.presents_as);
        }
    }
    std::vector<SpeakerRow> rows;
    rows.reserve(this->speakers_.size());
    for (const Speaker& speaker : this->speakers_) {
        const QString key = speaker.key();
        // One row for a speaker and the unknown device that presents itself as it
        if (!replaced_keys.isEmpty() && replaced_keys.contains(key)) {
            continue;
        }
        speaker_menu::Output output;
        output.in_group = speaker.facts.ticked || !speaker.presents_as.isEmpty();
        output.plays = speaker.facts.connected && speaker.facts.in_cast && speaker.has_player &&
                       !speaker.cant_play;
        output.is_discovered = speaker.listed;
        output.connection = this->connection_of_(speaker);

        SpeakerRow row;
        row.id = key;
        row.name = speaker.name;
        row.in_group = output.in_group;
        row.plays = output.plays;
        row.paired = speaker.facts.paired;
        row.can_pair = speaker.can_pair;
        row.can_play = speaker_menu::can_play(output);
        row.row = speaker_menu::row(
            output, {.plays_groupable = this->plays_groupable_, .group_count = added});
        rows.push_back(std::move(row));
    }
    std::ranges::sort(rows, [](const SpeakerRow& a, const SpeakerRow& b) {
        const int by_name = QString::localeAwareCompare(a.name, b.name);
        return by_name != 0 ? by_name < 0 : a.id < b.id;
    });
    this->model_.set_rows(std::move(rows));
}

Connection CastEngine::connection_of_(const Speaker& speaker) const {
    if (!speaker.presents_as.isEmpty()) {
        return Connection::IDENTITY_CHANGED;
    }
    if (!speaker.facts.connected) {
        // The library dials a speaker it found; until that fails there is nothing to say
        return speaker.left_as.value_or(speaker.facts.ticked ? Connection::CONNECTING
                                                             : Connection::WAITING);
    }
    return speaker.cant_play ? Connection::CANT_PLAY : speaker_menu::connection(speaker.facts);
}

CastEngine::Speaker& CastEngine::speaker_for_(const ClientInfo& info) {
    const auto by_id = std::ranges::find_if(this->speakers_, [&info](const Speaker& speaker) {
        return !info.client_id.empty() && speaker.client_id == info.client_id;
    });
    if (by_id != this->speakers_.end()) {
        return *by_id;
    }
    // Found by browsing and not connected yet, it is known by its URL alone: the row it had
    // before it connected, or an added speaker's
    const auto by_url = std::ranges::find_if(this->speakers_, [&info](const Speaker& speaker) {
        return !info.url.empty() && speaker.url == info.url &&
               (speaker.client_id.empty() || info.client_id.empty());
    });
    if (by_url != this->speakers_.end()) {
        if (by_url->client_id.empty() && !info.client_id.empty()) {
            by_url->client_id = info.client_id;
            if (by_url->facts.ticked) {
                this->save_ticked_();
            }
        }
        return *by_url;
    }
    Speaker speaker;
    speaker.client_id = info.client_id;
    speaker.url = info.url;
    speaker.name = QString::fromStdString(info.name);
    return this->speakers_.emplace_back(std::move(speaker));
}

CastEngine::Speaker* CastEngine::find_(const QString& key) {
    const auto it = std::ranges::find_if(
        this->speakers_, [&key](const Speaker& speaker) { return speaker.key() == key; });
    return it == this->speakers_.end() ? nullptr : &*it;
}

CastEngine::Speaker* CastEngine::find_client_(const std::string& client_id) {
    const auto it = std::ranges::find_if(this->speakers_, [&client_id](const Speaker& speaker) {
        return !client_id.empty() && speaker.client_id == client_id;
    });
    return it == this->speakers_.end() ? nullptr : &*it;
}

void CastEngine::set_ticked_(Speaker& speaker, bool ticked) {
    if (speaker.facts.ticked != ticked) {
        speaker.facts.ticked = ticked;
        this->save_ticked_();
    }
}

void CastEngine::untick_(Speaker& speaker) {
    this->set_ticked_(speaker, false);
    const std::optional<GroupId> lobby = this->server_->default_group();
    if (!speaker.facts.connected && !speaker.client_id.empty() && this->cast_exists_ && lobby) {
        // Gives up the place the library keeps for it in the cast group while it is away
        (void)this->server_->move_client(speaker.client_id, *lobby);
    }
}

void CastEngine::set_discovery_available_(bool available) {
    if (this->discovery_available_ != available) {
        this->discovery_available_ = available;
        emit this->discoveryAvailableChanged(available);
    }
}

// ==============================================================================
// Settings
// ==============================================================================

void CastEngine::load_settings_() {
    // A value that isn't a volume is no volume: read as 0 it would silence the speakers
    bool ok = false;
    const int volume = this->settings_.value("group_volume").toInt(&ok);
    if (ok && volume >= 0 && volume <= static_cast<int>(sendspin::server::MAX_VOLUME)) {
        this->volume_ = volume;
    }
    this->muted_ = this->settings_.value("group_muted", false).toBool();

    const int count = this->settings_.beginReadArray("added");
    for (int i = 0; i < count; i++) {
        this->settings_.setArrayIndex(i);
        Speaker speaker;
        speaker.client_id = this->settings_.value("client_id").toString().toStdString();
        speaker.url = this->settings_.value("url").toString().toStdString();
        // A speaker keeps the name from its hello while it's away
        speaker.name = this->settings_.value("name").toString();
        speaker.facts.ticked = true;
        if (!speaker.client_id.empty() && this->find_client_(speaker.client_id) == nullptr) {
            this->speakers_.push_back(std::move(speaker));
        }
    }
    this->settings_.endArray();
}

void CastEngine::save_ticked_() {
    this->settings_.remove("added");
    this->settings_.beginWriteArray("added");
    int index = 0;
    for (const Speaker& speaker : this->speakers_) {
        // Kept by client_id; one added before it ever connected is kept once it has
        if (!speaker.facts.ticked || speaker.client_id.empty()) {
            continue;
        }
        this->settings_.setArrayIndex(index++);
        this->settings_.setValue("client_id", QString::fromStdString(speaker.client_id));
        this->settings_.setValue("url", QString::fromStdString(speaker.url));
        this->settings_.setValue("name", speaker.name);
    }
    this->settings_.endArray();
}
