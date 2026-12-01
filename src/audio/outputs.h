#pragma once

#include "audio/player_formats.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>

#include <pipewire/pipewire.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

/// @brief An output device in the graph: a node with media.class Audio/Sink
struct OutputSink {
    uint32_t id{0};
    QByteArray name;        ///< node.name
    int priority{0};        ///< priority.session
    QString description{};  ///< node.description: the name the desktop shows

    bool operator==(const OutputSink&) const = default;
};

/// @brief Where what a server plays to this PC is heard: the output chosen in Settings, else the
/// system default. Never the Sendspin output, which would send it back in as the PC's own input:
/// with that as the default it is the last default that was another output, else the best other
/// one (docs/SPEC.md, "Loop guards").
/// @param chosen The output chosen in Settings; empty to follow the default
/// @param own The Sendspin output's node.name
/// @return A node.name; nullopt when there is nowhere to play
std::optional<QByteArray> choose_target(const std::vector<OutputSink>& sinks,
                                        const QByteArray& default_sink, const QByteArray& chosen,
                                        const QByteArray& own, const QByteArray& last_default);

/// @brief The PipeWire graph's outputs, as the session manager reports them: which exist, which
/// is the default, and the rates the daemon may run at. Without a daemon it keeps trying.
class Outputs : public QObject {
    Q_OBJECT

public:
    explicit Outputs(QByteArray own_sink = "sendspin", QObject* parent = nullptr);
    ~Outputs() override;

    /// @brief Connects and waits, briefly, for the graph to be listed. Retries by itself after a
    /// failure and when the daemon goes away.
    bool start();
    /// @brief Non-blocking start for the UI thread: connects on PipeWire's thread, emits ready()
    /// once the graph is listed or startFailed() on failure/timeout, and retries every 2 s.
    void start_async();
    void stop();

    /// @brief The output chosen in Settings, a node.name; empty to follow the default
    void set_chosen(const QByteArray& name);

    /// @brief choose_target() for the graph as it is; changes are signalled
    std::optional<QByteArray> target() const {
        return this->target_;
    }

    /// @brief The outputs Settings offers, the best first: every one but the Sendspin output
    const std::vector<OutputSink>& choices() const {
        return this->choices_;
    }

    /// @brief name is the Sendspin output's
    bool is_own(const QByteArray& name) const {
        return name == this->own_sink_;
    }

    /// @brief The graph is listed; false while PipeWire can't be reached
    bool connected() const {
        return this->loop_ != nullptr && !this->connecting_;
    }

    /// @brief This PC's own output: the one the system uses, or used last before the Sendspin
    /// output; when that's gone, the best other one. nullopt when there is none.
    std::optional<OutputSink> local() const;

    /// @brief The system's default output is the Sendspin output
    bool own_is_default() const;

    /// @brief The output the user chose as the default, which may be unplugged; empty for none
    QByteArray configured_default() const;

    /// @brief Makes the Sendspin output the user's choice of default, or puts back exactly the
    /// choice it replaced, kept across a restart. The session manager carries it out, so
    /// own_is_default() follows later.
    /// @return false when it can't be done: no session manager, or no Sendspin output to choose
    bool set_own_default(bool own);

    ClockRates clock() const;

    /// @brief Asks an output what it plays. Waits for the answer, briefly; empty without one.
    SinkFormats formats(const QByteArray& sink);
    /// @brief Non-blocking formats() for the UI thread: invokes done with the probed formats (or
    /// empty on failure/timeout).
    void probe_formats_async(const QByteArray& sink, std::function<void(SinkFormats)> done);

signals:
    void ready();
    void startFailed();
    void targetChanged();
    /// The outputs, the default or connected() may have changed
    void changed();

private:
    struct Metadata {
        uint32_t id{0};  ///< the global's, to know it by when it goes
        pw_proxy* proxy{nullptr};
        spa_hook hook{};
    };

    static void on_global(void* data, uint32_t id, uint32_t permissions, const char* type,
                          uint32_t version, const spa_dict* props);
    static void on_global_remove(void* data, uint32_t id);
    static void on_core_done(void* data, uint32_t id, int seq);
    static void on_core_error(void* data, uint32_t id, int seq, int res, const char* message);
    /// Writes default.configured.audio.sink; empty clears it. Caller holds the loop lock.
    bool configure_(const QByteArray& name);
    static int on_default(void* data, uint32_t subject, const char* key, const char* type,
                          const char* value);
    static int on_setting(void* data, uint32_t subject, const char* key, const char* type,
                          const char* value);
    static void on_node_param(void* data, int seq, uint32_t id, uint32_t index, uint32_t next,
                              const spa_pod* param);

    bool connect_core_();
    void on_async_synced_(uint64_t generation);
    void on_async_failed_(uint64_t generation);
    void on_probe_done_(uint64_t generation, SinkFormats formats);
    void cancel_probe_();
    void bind_metadata_(Metadata& metadata, uint32_t id, bool settings);
    static void unbind_metadata_(Metadata& metadata);
    /// Starts a round trip to the daemon and waits it out. Caller holds the loop lock.
    bool sync_(int timeout_ms);
    /// From PipeWire's thread: has the event loop look at the graph again
    void changed_();
    void update_target_();
    void lost_();

    const QByteArray own_sink_;
    QByteArray chosen_;
    std::optional<QByteArray> target_;
    std::vector<OutputSink> choices_;
    QTimer retry_;
    QTimer sync_timeout_;
    QTimer probe_timeout_;
    std::atomic<uint64_t> generation_{0};
    bool connecting_{false};
    std::function<void(SinkFormats)> probe_done_;

    pw_thread_loop* loop_{nullptr};
    pw_context* context_{nullptr};
    pw_core* core_{nullptr};
    pw_registry* registry_{nullptr};
    spa_hook core_hook_{};
    spa_hook registry_hook_{};

    // Written on PipeWire's thread, read under the loop lock
    Metadata default_metadata_;
    Metadata settings_metadata_;
    std::vector<OutputSink> sinks_;
    QByteArray default_sink_;
    QByteArray configured_sink_;  ///< the user's choice, which the default follows while it exists
    QByteArray last_default_;     ///< the last default that was not the Sendspin output
    ClockRates clock_;
    int sync_seq_{0};
    bool synced_{false};
    bool core_failed_{false};
    bool async_starting_{false};
    SinkFormats* asked_{nullptr};  ///< where formats() / probe_formats_async() collects its answer
    pw_proxy* probe_node_{nullptr};
    spa_hook probe_hook_{};
    int probe_sync_seq_{0};
    SinkFormats probe_formats_;
};
