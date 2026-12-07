#include "widget/wphasemeter.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <algorithm>
#include <cmath>

#include "mixer/basetrackplayer.h"
#include "mixer/playermanager.h"
#include "moc_wphasemeter.cpp"
#include "skin/legacy/skincontext.h"
#include "track/beats.h"
#include "track/cue.h"
#include "track/track.h"
#include "waveform/visualplayposition.h"

namespace {

QString formatBarCountdown(double beatsRemaining) {
    const double clamped = std::max(0.01, beatsRemaining);
    const int ceilBeats = static_cast<int>(std::ceil(clamped));
    const int bars = (ceilBeats - 1) / 4;
    const int beatInBar = ((ceilBeats - 1) % 4) + 1;
    return QStringLiteral("-%1.%2Bars").arg(bars).arg(beatInBar);
}

} // namespace

WPhaseMeter::WPhaseMeter(PlayerManager* players, QWidget* parent)
        : WWidget(parent), m_players(players) {
}

void WPhaseMeter::setup(const QDomNode& node, const SkinContext& context) {
    m_vertical = context.selectString(node, QStringLiteral("Orientation")) ==
            QStringLiteral("vertical");
    m_leftInset = std::max(0, context.selectInt(node, QStringLiteral("LeftInset")));
}

void WPhaseMeter::slotRenderVSync(VSyncThread* thread) {
    if (!isVisible()) {
        return;
    }
    for (int d = 0; d < 2; ++d) {
        m_phase[d] = -1.0;
        m_barCountdown[d].clear();

        const QString group = QStringLiteral("[Channel%1]").arg(d + 1);
        auto* player = m_players->getPlayer(group);
        const auto track = player ? player->getLoadedTrack() : TrackPointer();
        if (!track) {
            continue;
        }
        const auto beats = track->getBeats();
        const auto visual = VisualPlayPosition::getVisualPlayPosition(group);
        if (!beats || !visual || !visual->isValid()) {
            continue;
        }
        double play = 0.0;
        double slip = 0.0;
        visual->getPlaySlipAtNextVSync(thread, &play, &slip);
        const double sampleRate = track->getSampleRate().toDouble();
        const double samples = play * track->getDuration() * sampleRate * 2.0;
        if (!std::isfinite(samples)) {
            continue;
        }

        const auto pos = mixxx::audio::FramePos::fromEngineSamplePos(samples);
        auto next = beats->iteratorFrom(pos);
        if (next == beats->cend()) {
            continue;
        }

        double span = 0.0;
        int beatIndex = 0;
        double frac = 0.0;

        if (next == beats->cbegin()) {
            auto afterNext = next;
            ++afterNext;
            if (afterNext != beats->cend()) {
                span = afterNext->toEngineSamplePos() - next->toEngineSamplePos();
            } else {
                const double bpm = track->getBpm();
                if (bpm > 1.0 && sampleRate > 0.0) {
                    span = (sampleRate * 2.0 * 60.0) / bpm;
                }
            }
            if (span <= 0.0) {
                continue;
            }
            const double beatsBeforeFirst = (next->toEngineSamplePos() - samples) / span;
            const double wrapped = std::fmod(-beatsBeforeFirst, 4.0);
            m_phase[d] = wrapped < 0.0 ? wrapped + 4.0 : wrapped;
            m_barCountdown[d] = formatBarCountdown(beatsBeforeFirst);
            continue;
        }

        auto prev = next;
        --prev;
        const double start = prev->toEngineSamplePos();
        span = next->toEngineSamplePos() - start;
        if (span <= 0.0) {
            continue;
        }

        frac = qBound(0.0, (samples - start) / span, 1.0);
        beatIndex = static_cast<int>(prev - beats->cfirstmarker());
        const int mod4 = ((beatIndex % 4) + 4) % 4;
        m_phase[d] = std::fmod(static_cast<double>(mod4) + frac, 4.0);

        // Compute Rekordbox 7 -X.YBars countdown to the nearest upcoming hotcue/cue,
        // or fall back to the next 4-bar phrase downbeat when no cue lies ahead.
        bool hasUpcomingCue = false;
        double nearestCueBeats = 0.0;
        const QList<CuePointer> cues = track->getCuePoints();
        for (const auto& pCue : cues) {
            if (!pCue) {
                continue;
            }
            const auto cueType = pCue->getType();
            if (cueType != mixxx::CueType::HotCue &&
                    cueType != mixxx::CueType::MainCue &&
                    cueType != mixxx::CueType::Intro &&
                    cueType != mixxx::CueType::Outro) {
                continue;
            }
            const auto cuePos = pCue->getPosition();
            if (!cuePos.isValid() || !(pos < cuePos)) {
                continue;
            }
            const double cueBeats = (cuePos.toEngineSamplePos() - samples) / span;
            if (cueBeats > 0.02 && (!hasUpcomingCue || cueBeats < nearestCueBeats)) {
                nearestCueBeats = cueBeats;
                hasUpcomingCue = true;
            }
        }

        if (hasUpcomingCue && nearestCueBeats <= 256.0) {
            m_barCountdown[d] = formatBarCountdown(nearestCueBeats);
        } else {
            const int mod16 = ((beatIndex % 16) + 16) % 16;
            const double beatInPhrase = std::fmod(static_cast<double>(mod16) + frac, 16.0);
            const double beatsToNextPhrase = 16.0 - beatInPhrase;
            m_barCountdown[d] = formatBarCountdown(beatsToNextPhrase);
        }
    }
    update();
}

void WPhaseMeter::paintEvent(QPaintEvent*) {
    if (!isVisible()) {
        return;
    }
    QPainter p(this);
    p.setRenderHint(QPainter::TextAntialiasing, true);
    p.fillRect(rect(), QColor(QStringLiteral("#080808")));

    if (m_vertical) {
        p.translate(width(), 0);
        p.rotate(90);
        const double w = static_cast<double>(height());
        const double h = static_cast<double>(width());
        const QColor colors[] = {
                QColor(QStringLiteral("#00A8FF")),
                QColor(QStringLiteral("#FF8A00"))};
        for (int d = 0; d < 2; ++d) {
            for (int b = 0; b < 4; ++b) {
                const double x = static_cast<double>(b) * w / 4.0 + w / 8.0;
                p.setPen(QPen(QColor(QStringLiteral("#454b51")), 1));
                p.drawLine(QPointF(x, static_cast<double>(d) * h / 2.0 + 2.0),
                        QPointF(x, static_cast<double>(d + 1) * h / 2.0 - 2.0));
            }
            if (m_phase[d] >= 0.0) {
                const double x = m_phase[d] * w / 4.0;
                p.setPen(QPen(colors[d], 2));
                p.drawLine(QPointF(x, static_cast<double>(d) * h / 2.0),
                        QPointF(x, static_cast<double>(d + 1) * h / 2.0));
            }
        }
        if (m_phase[0] >= 0.0 && m_phase[1] >= 0.0) {
            const double delta = std::remainder(m_phase[0] - m_phase[1], 1.0);
            p.setPen(QPen(Qt::white, 2));
            const double x = w / 2.0 + delta * w / 2.0;
            p.drawLine(QPointF(x, h / 2.0 - 3.0), QPointF(x, h / 2.0 + 3.0));
        }
        return;
    }

    // Horizontal Rekordbox 7 phase bar + iconic center -X.YBars readout
    const double w = static_cast<double>(width());
    const double h = static_cast<double>(height());
    const double left = static_cast<double>(m_leftInset);
    const double spanW = std::max(1.0, w - left);
    const double playheadX = left + spanW * 0.5;

    // Subtle left inset divider aligning with ZoomRail
    if (m_leftInset > 0) {
        p.fillRect(QRectF(0.0, 0.0, left, h), QColor(QStringLiteral("#141414")));
        p.setPen(QPen(QColor(QStringLiteral("#282828")), 1));
        p.drawLine(QPointF(left - 0.5, 0.0), QPointF(left - 0.5, h));
    }

    // Bottom hairline separating phase bar from scrolling waveforms
    p.setPen(QPen(QColor(QStringLiteral("#222222")), 1));
    p.drawLine(QPointF(0.0, h - 0.5), QPointF(w, h - 0.5));

    // Crisp Rekordbox 7 horizontal phase-bar ticks across both deck lanes
    const QColor deckColors[] = {
            QColor(QStringLiteral("#00A8FF")),
            QColor(QStringLiteral("#FF8A00"))};
    const double laneH = (h - 2.0) * 0.5;
    for (int d = 0; d < 2; ++d) {
        const double y0 = 1.0 + static_cast<double>(d) * laneH;
        const double y1 = y0 + laneH - 1.0;
        for (int b = 0; b < 4; ++b) {
            const double tickX = left + (static_cast<double>(b) + 0.5) * (spanW / 4.0);
            p.setPen(QPen(QColor(QStringLiteral("#363B40")), 1));
            p.drawLine(QPointF(tickX, y0 + 1.5), QPointF(tickX, y1 - 1.5));
        }
        if (m_phase[d] >= 0.0) {
            const double px = left + (m_phase[d] / 4.0) * spanW;
            p.setPen(QPen(deckColors[d], 2));
            p.drawLine(QPointF(px, y0 + 0.5), QPointF(px, y1 - 0.5));
        }
    }

    // Phase-alignment delta pip around center playhead when both decks are loaded
    if (m_phase[0] >= 0.0 && m_phase[1] >= 0.0) {
        const double delta = std::remainder(m_phase[0] - m_phase[1], 1.0);
        const double pipX = playheadX + delta * std::min(80.0, spanW * 0.12);
        p.setPen(QPen(QColor(QStringLiteral("#E8E8E8")), 2));
        p.drawLine(QPointF(pipX, h * 0.5 - 3.0), QPointF(pipX, h * 0.5 + 3.0));
    }

    // Center red playhead continuation tick directly above scrolling waveform playhead
    p.setPen(QPen(QColor(QStringLiteral("#E63223")), 1.5));
    p.drawLine(QPointF(playheadX, 0.0), QPointF(playheadX, h));

    // Iconic Rekordbox 7 cyan/blue -X.YBars countdown readout right beside center playhead
    QFont barFont(QStringLiteral("Arial"));
    barFont.setPixelSize(11);
    barFont.setBold(true);
    p.setFont(barFont);
    const QFontMetrics fm(barFont);

    const bool hasD1 = !m_barCountdown[0].isEmpty();
    const bool hasD2 = !m_barCountdown[1].isEmpty();

    if (hasD1) {
        const int tw = fm.horizontalAdvance(m_barCountdown[0]);
        const QRectF bgRect(playheadX - static_cast<double>(tw) - 10.0,
                0.0,
                static_cast<double>(tw) + 8.0,
                h - 1.0);
        p.fillRect(bgRect, QColor(8, 8, 8, 225));
        p.setPen(QColor(QStringLiteral("#4DA6FF")));
        p.drawText(bgRect.adjusted(0.0, 0.0, -3.0, 0.0),
                Qt::AlignRight | Qt::AlignVCenter,
                m_barCountdown[0]);
    }
    if (hasD2) {
        const int tw = fm.horizontalAdvance(m_barCountdown[1]);
        const QRectF bgRect = hasD1
                ? QRectF(playheadX + 2.0,
                          0.0,
                          static_cast<double>(tw) + 8.0,
                          h - 1.0)
                : QRectF(playheadX - static_cast<double>(tw) - 10.0,
                          0.0,
                          static_cast<double>(tw) + 8.0,
                          h - 1.0);
        p.fillRect(bgRect, QColor(8, 8, 8, 225));
        p.setPen(hasD1 ? QColor(QStringLiteral("#F2993C")) : QColor(QStringLiteral("#4DA6FF")));
        p.drawText(hasD1 ? bgRect.adjusted(3.0, 0.0, 0.0, 0.0)
                         : bgRect.adjusted(0.0, 0.0, -3.0, 0.0),
                (hasD1 ? Qt::AlignLeft : Qt::AlignRight) | Qt::AlignVCenter,
                m_barCountdown[1]);
    }
}
