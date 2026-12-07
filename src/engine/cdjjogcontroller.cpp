#include "engine/cdjjogcontroller.h"

#include <algorithm>
#include <cmath>
#include <limits>

CDJJogController* CDJJogController::forDeck(int deck) {
    // Process-lifetime storage avoids a controller close/audio teardown race.
    static std::array<CDJJogController, 16> decks;
    return deck >= 1 && deck <= 16 ? &decks[deck - 1] : nullptr;
}

bool CDJJogController::enqueue(Kind kind, int16_t ticks, uint8_t flags, int64_t us) {
    if (kind == SessionReset) {
        invalidateSession();
        return true;
    }
    std::lock_guard<std::mutex> lock(m_enqueueMutex);
    const auto w = m_write.load(std::memory_order_relaxed);
    if (w - m_read.load(std::memory_order_acquire) == kCapacity) {
        // Never overwrite a slot the consumer may be reading. Fail closed:
        // invalidate the whole gesture, releasing touch even if this was Up.
        invalidateSession();
        return false;
    }
    m_events[w & (kCapacity - 1)] = {
            m_generation.load(std::memory_order_acquire), kind, ticks, flags, us};
    m_write.store(w + 1, std::memory_order_release);
    return true;
}

void CDJJogController::invalidateSession() {
    m_generation.fetch_add(1, std::memory_order_acq_rel);
}

void CDJJogController::reset() {
    invalidateSession();
    m_touch = false;
    m_initialized = false;
    m_positionMode = false;
    m_state = State::Idle;
    m_hand = m_bend = m_currentBend = m_prevRate = m_inertia = m_guard = 0;
    m_inertiaTau = 0.24;
    m_lastTurnUs = 0;
    touch.store(false, std::memory_order_relaxed);
    active.store(false, std::memory_order_relaxed);
}

void CDJJogController::setVinylMode(bool enabled) {
    m_vinyl = enabled;
    if (!enabled && m_state == State::TouchScratch) {
        m_state = State::Idle;
        m_positionMode = false;
    }
}

void CDJJogController::notifySeek(double pos) {
    if (m_initialized) {
        m_target += pos - m_prevPosition;
    }
    m_prevPosition = m_position = pos;
}

double CDJJogController::trajectory(double oldRate, double newRate, int n) {
    if (oldRate * newRate < 0) {
        const int a = n / 2, b = n - a;
        return oldRate * (a + 1) / 2.0 + newRate * (b - 1) / 2.0;
    }
    return oldRate * (n + 1) / 2.0 + newRate * (n - 1) / 2.0;
}

double CDJJogController::process(double pos, double release, int n, double base, double sr, bool bypass, int wraps, double trigger, double target) {
    if (n < 4 || base <= 0 || sr <= 0 || !std::isfinite(pos)) {
        return release;
    }
    constexpr double kBendTau = 0.045;
    constexpr double kMaxBendRate = 0.35;
    constexpr double kMaxBendSeconds = kMaxBendRate * kBendTau;
    const double dt = n * base / sr;
    const double tick = sr * (60.0 / (100.0 / 3.0)) / 720.0;
    const auto generation = m_generation.load(std::memory_order_acquire);
    if (generation != m_seenGeneration) {
        m_seenGeneration = generation;
        m_state = State::Idle;
        m_touch = m_positionMode = m_initialized = false;
        m_bend = m_currentBend = m_hand = m_guard = 0;
        m_inertiaTau = 0.24;
        m_lastTurnUs = 0;
    }
    if (!m_initialized) {
        m_prevPosition = m_target = pos;
        m_prevRate = release;
        m_initialized = true;
    }
    // Rebase the target to the wrapped coordinate system. Equivalently the
    // consumed displacement is pos-prev + wraps*(trigger-target).
    const double actualDelta = pos - m_prevPosition + wraps * (trigger - target);
    m_target = pos + (m_target - m_prevPosition) - actualDelta;
    m_position = pos;
    m_prevPosition = pos;
    m_guard = std::max(0.0, m_guard - dt);
    const double alpha = -std::expm1(-dt / 0.009);
    double handDelta = 0;
    const auto end = m_write.load(std::memory_order_acquire);
    auto r = m_read.load(std::memory_order_relaxed);
    // Snapshot end: at most kCapacity events, even while producer is running.
    while (r != end) {
        const Event e = m_events[r & (kCapacity - 1)];
        ++r;
        if (e.generation != generation || bypass) {
            continue;
        }
        switch (e.kind) {
        case SetVinylMode:
            setVinylMode(e.flags != 0);
            break;
        case TouchDown:
            m_touch = true;
            m_hand = m_bend = m_currentBend = m_guard = handDelta = 0;
            m_lastTurnUs = e.timestampUs;
            if (m_vinyl && e.flags == 0) {
                m_target = pos;
                m_positionMode = true;
                m_state = State::TouchScratch;
            } else {
                m_positionMode = false;
                m_state = State::Idle;
            }
            break;
        case TouchUp: {
            const double releaseHand = (handDelta != 0.0)
                    ? (m_hand + alpha * (handDelta / (sr * dt) - m_hand))
                    : m_hand;
            m_touch = false;
            m_direction = releaseHand;
            m_guard = 0.08;
            m_positionMode = false;
            if (m_state == State::TouchScratch) {
                if (release == 0) {
                    // Paused cueing: stop dead immediately unless a deliberate massive flick.
                    if (std::abs(releaseHand) >= 5.5) {
                        m_inertia = releaseHand;
                        m_inertiaTau = 0.14;
                        m_state = State::ThrowInertia;
                    } else {
                        m_state = State::Idle;
                    }
                } else {
                    // Playing: Rekordbox-authentic backspin / hard whip thresholds.
                    if (releaseHand <= -3.0 || releaseHand >= 4.5) {
                        m_inertia = releaseHand;
                        m_inertiaTau = 0.24;
                        m_state = State::ThrowInertia;
                    } else {
                        m_state = State::Idle;
                    }
                }
            } else {
                m_state = State::Idle;
            }
            break;
        }
        case PlatterTurn:
        case RimTurn:
        case ShiftSearch: {
            // Never allow stray rim ticks to clobber active Vinyl touch scratch.
            if (e.kind == RimTurn && m_touch && m_vinyl) {
                break;
            }
            if (e.kind == RimTurn &&
                    (m_state == State::ThrowInertia || m_guard > 0) &&
                    e.deltaTicks * m_direction >= 0) {
                break;
            }
            if (e.kind == ShiftSearch ||
                    (e.kind == PlatterTurn && m_touch && m_vinyl) || release == 0) {
                if (!m_positionMode) {
                    m_target = pos;
                }
                m_positionMode = true;
                double step = tick * e.deltaTicks;
                if (e.kind == ShiftSearch) {
                    step *= 8.0;
                    m_state = State::FastSeek;
                } else if (m_touch && m_vinyl && e.kind == PlatterTurn) {
                    m_state = State::TouchScratch;
                    handDelta += step;
                } else {
                    step *= 0.65;
                    m_state = State::RimBend;
                }
                m_target += step;
            } else {
                // Impulse response in seconds: integral independent of callback
                // size. Timestamp velocity shapes fast pulls without a boxcar.
                const double elapsed = m_lastTurnUs ? std::max(0.001, (e.timestampUs - m_lastTurnUs) * 1e-6) : 0.01;
                const double velocity = std::abs(e.deltaTicks / elapsed);
                m_bend += e.deltaTicks * 0.00028 * (1.0 + std::min(velocity / 2500.0, 0.75));
                m_bend = std::clamp(m_bend, -kMaxBendSeconds, kMaxBendSeconds);
                if (m_state != State::ThrowInertia) {
                    m_state = State::RimBend;
                }
            }
            m_lastTurnUs = e.timestampUs;
            break;
        }
        default:
            break;
        }
    }
    m_read.store(r, std::memory_order_release);
    if (bypass) {
        m_touch = m_positionMode = false;
        m_state = State::Idle;
        m_bend = m_currentBend = 0;
    }
    m_hand += alpha * (handDelta / (sr * dt) - m_hand);
    double result = release;
    m_currentBend = 0.0;
    if (m_positionMode) {
        const double error = m_target - pos;
        if (m_state == State::TouchScratch && std::abs(error) < 0.01 &&
                handDelta == 0 && std::abs(m_prevRate) < 0.001) {
            result = 0.0;
        } else {
            // Critically-damped error closure accounting for EBSL's linear
            // ramp coast (a * m_prevRate): eliminates both the -1 pole
            // oscillation and rubber-band overshoot bounce on stop.
            const double aSame = (n + 1) / 2.0 * base;
            const double ySame = error - aSame * m_prevRate;
            if (m_prevRate == 0.0 || ySame * m_prevRate >= 0.0) {
                result = std::clamp(alpha * ySame / (n * base), -32.0, 32.0);
            } else {
                const double aOpp = (n / 2 + 1) / 2.0 * base;
                const double bOpp = (n - n / 2 - 1) / 2.0 * base;
                const double yOpp = error - aOpp * m_prevRate;
                if (yOpp * m_prevRate < 0.0) {
                    result = std::clamp(alpha * yOpp / (bOpp + aSame), -32.0, 32.0);
                } else {
                    result = 0.0;
                }
            }
        }
        if (m_state != State::TouchScratch && std::abs(error) < 0.01 && std::abs(m_prevRate) < 0.0001) {
            m_positionMode = m_touch && m_vinyl;
            m_state = m_positionMode ? State::TouchScratch : State::Idle;
            result = m_positionMode ? 0 : release;
        }
    } else if (m_state == State::ThrowInertia) {
        m_inertia = release + (m_inertia - release) * std::exp(-dt / m_inertiaTau);
        result = m_inertia;
        if (std::abs(result - release) < 0.01) {
            m_state = State::Idle;
            result = release;
        }
    }
    const double decay = std::exp(-dt / kBendTau);
    if (!m_positionMode && m_bend != 0) {
        const double bendRate = std::clamp(m_bend * (1.0 - decay) / dt, -kMaxBendRate, kMaxBendRate);
        result += bendRate;
        if (m_state == State::RimBend && release > 0) {
            result = std::max(result, std::max(0.20 * release, 0.05));
        }
        if (m_state == State::RimBend) {
            m_currentBend = result - release;
        }
        m_bend *= decay;
        if (std::abs(m_bend) < 5e-6) {
            m_bend = 0;
            if (m_state == State::RimBend)
                m_state = State::Idle;
        }
    }
    result = std::clamp(result, -32.0, 32.0);
    m_prevRate = result;
    touch.store(m_touch, std::memory_order_relaxed);
    active.store(m_touch || m_state != State::Idle, std::memory_order_relaxed);
    vinyl.store(m_vinyl, std::memory_order_relaxed);
    return result;
}
