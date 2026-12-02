#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QTimer>

#include <pipewire/pipewire.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>

/// @brief One block of what apps played to the Sendspin output. Valid only during the callback.
struct CapturedBlock {
    const float* samples;  ///< interleaved, SendspinOutput::CHANNELS per frame
    uint32_t frames;
    uint32_t rate;
    /// Graph time of the first frame, CLOCK_MONOTONIC_RAW ns: the Sendspin libraries' clock.
    int64_t capture_time_ns;
    bool silent;  ///< every sample is zero
};

/// @brief True when every sample is digital silence.
bool is_silent(const float* samples, size_t count);

/// @brief The "Sendspin" output device: a PipeWire Audio/Sink node whose input is handed to a
/// consumer. The node lives from start() until stop() or the end of the process.
class SendspinOutput : public QObject {
    Q_OBJECT

public:
    static constexpr uint32_t CHANNELS = 2;
    static constexpr uint32_t RATE = 48000;

    /// Called on PipeWire's realtime thread: no locks, allocation or blocking calls.
    /// The graph only runs the node while a player is linked to it, so the end of playback is
    /// the blocks stopping, not a run of silent ones.
    using Consumer = std::function<void(const CapturedBlock&)>;

    /// @param node_name The node's `node.name`, which the session manager keys its saved volume
    /// on. Tests pass their own so they leave the app's alone.
    explicit SendspinOutput(QObject* parent = nullptr, QByteArray node_name = "sendspin");
    ~SendspinOutput() override;

    /// @brief Sets where captured audio goes. Only while stopped.
    void set_consumer(Consumer consumer);

    /// @brief Creates the node and waits for the graph to take it. A failure, and a node lost
    /// later, is retried every 2 s until stop().
    /// @param error Set to the reason on failure, if given.
    bool start(QString* error = nullptr);
    /// @brief Non-blocking start for the UI thread: connects on PipeWire's thread, emits started()
    /// once the graph takes the node, and retries every 2 s on failure or loss until stop().
    void start_async();
    void stop();

    const QByteArray& node_name() const {
        return this->node_name_;
    }

    /// @brief The node's id in the graph, or PW_ID_ANY while stopped.
    uint32_t node_id() const;

    /// @brief The rate the graph last negotiated. 0 until it has, which is when something first
    /// plays to the output.
    uint32_t rate() const {
        return this->rate_.load(std::memory_order_relaxed);
    }

    /// @brief Blocks since start() stamped with the time of their callback because the graph gave
    /// none: late by however far into the cycle the callback ran.
    uint64_t untimed_blocks() const {
        return this->untimed_blocks_.load(std::memory_order_relaxed);
    }

    /// @brief The node's volume as the desktop shows it (cubic), 1.0 being 100 %.
    float volume() const {
        return this->volume_;
    }
    bool muted() const {
        return this->muted_;
    }

    /// PipeWire applies both to the captured audio. The session manager restores the node's saved
    /// volume shortly after start(), over anything set before then.
    void set_volume(float volume);
    void set_muted(bool muted);

    /// @brief Reports how long after its capture time a frame is heard, for players that keep
    /// A/V sync against the output's latency.
    void set_latency(int64_t latency_ns);

signals:
    void started();
    void rateChanged(quint32 rate);
    void volumeChanged(float volume);
    void mutedChanged(bool muted);
    /// The graph dropped the node (daemon gone, or an error).
    void lost(const QString& reason);

private:
    bool connect_stream_(QString* error);
    void on_async_started_(uint64_t generation);
    void on_async_failed_(uint64_t generation, const QString& reason);
    void report_failure_(const QString& reason);

    static void on_state_changed(void* data, pw_stream_state old, pw_stream_state state,
                                 const char* error);
    static void on_param_changed(void* data, uint32_t id, const spa_pod* param);
    static void on_control_info(void* data, uint32_t id, const pw_stream_control* control);
    static void on_process(void* data);

    int64_t capture_time_ns_(uint32_t rate);
    void publish_latency_();

    const QByteArray node_name_;
    Consumer consumer_;

    pw_thread_loop* loop_{nullptr};
    pw_stream* stream_{nullptr};
    QTimer retry_;
    QTimer start_timeout_;
    bool failing_{false};  ///< a failed start_async() was reported and none has succeeded since
    std::atomic<uint64_t> generation_{0};
    std::atomic<int> state_{PW_STREAM_STATE_UNCONNECTED};
    std::atomic<bool> async_starting_{false};
    std::atomic<bool> connected_{false};  ///< taken by the graph, so losing it is reported
    std::atomic<uint32_t> rate_{0};
    std::atomic<uint64_t> untimed_blocks_{0};
    std::atomic<int64_t> latency_ns_{0};

    float volume_{1.0F};
    bool muted_{false};
};
