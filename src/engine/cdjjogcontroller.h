#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

// No Qt dependencies: process/reset/notifySeek are audio-thread-only. enqueue
// is MPSC-safe across Controller and GUI threads without blocking the audio
// thread. Session invalidation is a separate atomic channel, safe from any
// thread.
class CDJJogController {
  public:
    enum Kind : uint8_t { TouchDown,
        TouchUp,
        PlatterTurn,
        RimTurn,
        ShiftSearch,
        SetVinylMode,
        SessionReset };
    enum class State { Idle,
        TouchScratch,
        ThrowInertia,
        RimBend,
        FastSeek };
    struct Event {
        uint32_t generation;
        uint8_t kind;
        int16_t deltaTicks;
        uint8_t flags;
        int64_t timestampUs;
    };
    static constexpr unsigned kCapacity = 256;
    static CDJJogController* forDeck(int deck);
    bool enqueue(Kind kind, int16_t ticks, uint8_t flags, int64_t timestampUs);
    void invalidateSession();
    void reset();
    void setVinylMode(bool enabled);
    void notifySeek(double framePosition);
    double process(double position, double releaseRate, int frames, double baseRate, double trackSampleRate, bool bypass = false, int wraps = 0, double trigger = 0, double target = 0);
    bool scratching() const {
        return m_state == State::TouchScratch ||
                m_state == State::ThrowInertia || m_positionMode;
    }
    State state() const {
        return m_state;
    }
    double trackingError() const {
        return m_target - m_position;
    }
    double currentBend() const {
        return m_currentBend;
    }
    bool isBending() const {
        return m_state == State::RimBend && m_currentBend != 0.0;
    }
    std::atomic<bool> touch{false}, active{false}, vinyl{true};
    // Exact discrete integral of EngineBufferScaleLinear (old endpoint included,
    // new endpoint excluded); opposite signs use two half-block ramps.
    static double trajectory(double oldRate, double newRate, int frames);

  private:
    std::mutex m_enqueueMutex;
    std::array<Event, kCapacity> m_events{};
    alignas(64) std::atomic<uint32_t> m_write{0};
    alignas(64) std::atomic<uint32_t> m_read{0};
    std::atomic<uint32_t> m_generation{1};
    uint32_t m_seenGeneration = 1;
    State m_state = State::Idle;
    bool m_touch = false, m_vinyl = true, m_initialized = false;
    bool m_positionMode = false;
    double m_position = 0, m_prevPosition = 0, m_target = 0;
    double m_prevRate = 0, m_hand = 0, m_inertia = 0, m_inertiaTau = 0.24;
    double m_bend = 0, m_currentBend = 0;
    double m_guard = 0, m_direction = 0;
    int64_t m_lastTurnUs = 0;
};
static_assert(std::atomic<uint32_t>::is_always_lock_free, "RT queue requires lock-free indices");
static_assert(std::atomic<bool>::is_always_lock_free, "RT telemetry requires lock-free atomics");
