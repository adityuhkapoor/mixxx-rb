#include "widget/wjogdisplay.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QHideEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QShowEvent>
#include <QWheelEvent>
#include <QtMath>
#include <algorithm>
#include <cmath>

#include "control/controlproxy.h"
#include "engine/cdjjogcontroller.h"
#include "moc_wjogdisplay.cpp"
#include "skin/legacy/skincontext.h"
#include "util/color/rgbcolor.h"
#include "util/time.h"
#include "waveform/visualplayposition.h"

namespace {

// 50 fps is smooth enough for the platter marker and stays cheap.
constexpr int kRenderIntervalMs = 20;

inline QPointF unitVector(double degrees) {
    // 0 degrees is 12 o'clock, angles increase clockwise.
    const double radians = qDegreesToRadians(degrees - 90.0);
    return QPointF(std::cos(radians), std::sin(radians));
}

inline QPointF pointOnCircle(const QPointF& center, qreal radius, double degrees) {
    return center + unitVector(degrees) * radius;
}

} // namespace

WJogDisplay::WJogDisplay(const QString& group, QWidget* parent)
        : WWidget(parent),
          m_group(group),
          m_pPlayPosition(new ControlProxy(
                  group, QStringLiteral("playposition"), this, ControlFlag::NoAssertIfMissing)),
          m_pDuration(new ControlProxy(
                  group, QStringLiteral("duration"), this, ControlFlag::NoAssertIfMissing)),
          m_pCuePoint(new ControlProxy(
                  group, QStringLiteral("cue_point"), this, ControlFlag::NoAssertIfMissing)),
          m_pTrackSampleRate(new ControlProxy(
                  group, QStringLiteral("track_samplerate"), this, ControlFlag::NoAssertIfMissing)),
          m_pTrackLoaded(new ControlProxy(
                  group, QStringLiteral("track_loaded"), this, ControlFlag::NoAssertIfMissing)),
          m_pPlay(new ControlProxy(
                  group, QStringLiteral("play"), this, ControlFlag::NoAssertIfMissing)),
          m_pSlipEnabled(new ControlProxy(
                  group, QStringLiteral("slip_enabled"), this, ControlFlag::NoAssertIfMissing)),
          m_pVisualBpm(new ControlProxy(
                  group, QStringLiteral("visual_bpm"), this, ControlFlag::NoAssertIfMissing)),
          m_pRate(new ControlProxy(
                  group, QStringLiteral("rate"), this, ControlFlag::NoAssertIfMissing)),
          m_pRateRange(new ControlProxy(
                  group, QStringLiteral("rateRange"), this, ControlFlag::NoAssertIfMissing)),
          m_pRateDir(new ControlProxy(
                  group, QStringLiteral("rate_dir"), this, ControlFlag::NoAssertIfMissing)),
          m_pTrackColor(new ControlProxy(
                  group, QStringLiteral("track_color"), this, ControlFlag::NoAssertIfMissing)),
          m_playPosition(0.0),
          m_duration(0.0),
          m_cuePoint(-1.0),
          m_trackSampleRate(0.0),
          m_trackLoaded(false),
          m_playing(false),
          m_slipEnabled(false),
          m_visualBpm(0.0),
          m_rate(0.0),
          m_rateRange(0.0),
          m_rateDir(0.0),
          m_trackColor(-1.0),
          m_ringColor(0x2f, 0x8c, 0xff),
          m_ringTrackColor(0x3a, 0x3a, 0x40),
          m_markerColor(0xff, 0x2a, 0x2a),
          m_cueMarkerColor(0xff, 0x2a, 0x2a),
          m_slipColor(0xff, 0x2a, 0x2a),
          m_textColor(0xff, 0xff, 0xff),
          m_subTextColor(0x9f, 0xd4, 0xff),
          m_discColor(0x08, 0x08, 0x0a),
          m_ringWidth(8),
          m_useTrackColor(false) {
    if (group.startsWith(QStringLiteral("[Channel")) && group.endsWith(QLatin1Char(']'))) {
        bool ok = false;
        const int deck = group.mid(8, group.size() - 9).toInt(&ok);
        if (ok) {
            m_pCDJJog = CDJJogController::forDeck(deck);
        }
    }
    m_pJogTouch = new ControlProxy(group, "cdj_jog_touch", this);
    m_pJogActive = new ControlProxy(group, "cdj_jog_active", this);
    m_pCDJBypass = new ControlProxy(
            group, QStringLiteral("cdj_jog_bypass"), this, ControlFlag::NoAssertIfMissing);
    m_pScratchEnable = new ControlProxy(group, "scratch_position_enable", this);
    m_pScratchPosition = new ControlProxy(group, "scratch_position", this);
    m_pScratch2 = new ControlProxy(
            group, QStringLiteral("scratch2"), this, ControlFlag::NoAssertIfMissing);
    m_pScratch2Enable = new ControlProxy(group, "scratch2_enable", this);
    m_pJog = new ControlProxy(group, "jog", this);
    m_scratch2IdleTimer.setSingleShot(true);
    m_scratch2IdleTimer.setInterval(30);
    connect(&m_scratch2IdleTimer, &QTimer::timeout, this, [this]() {
        if (m_mouseDown && m_mouseScratch && !m_mouseUsedCDJ) {
            m_pScratch2->set(0.0);
        }
    });
    m_pJogTouch->connectValueChanged(this, [this](double v) { m_jogTouch = v > 0; update(); });
    m_pJogActive->connectValueChanged(this, [this](double v) { m_jogActive = v > 0; updateRenderTimer(); update(); });
    auto scratchChanged = [this](double) {
        m_scratching = m_pScratchEnable->toBool() || m_pScratch2Enable->toBool();
        updateRenderTimer();
        update();
    };
    m_pScratchEnable->connectValueChanged(this, scratchChanged);
    m_pScratch2Enable->connectValueChanged(this, scratchChanged);
    m_pPlayPosition->connectValueChanged(
            this,
            [this](double position) {
                m_playPosition = position;
                m_playPositionDirty = true;
                if (!m_playing) {
                    update();
                }
            });
    m_pDuration->connectValueChanged(
            this,
            [this](double duration) {
                m_duration = duration;
                update();
            });
    m_pCuePoint->connectValueChanged(
            this,
            [this](double cuePoint) {
                m_cuePoint = cuePoint;
                update();
            });
    for (int i = 0; i < 8; ++i) {
        m_pHotcuePositions[i] = new ControlProxy(group,
                QStringLiteral("hotcue_%1_position").arg(i + 1),
                this,
                ControlFlag::NoAssertIfMissing);
        m_pHotcuePositions[i]->connectValueChanged(this, [this](double) { update(); });
    }
    m_pTrackSampleRate->connectValueChanged(
            this,
            [this](double sampleRate) {
                m_trackSampleRate = sampleRate;
                update();
            });
    m_pTrackLoaded->connectValueChanged(
            this,
            [this](double loaded) {
                m_trackLoaded = loaded > 0.0;
                update();
            });
    m_pPlay->connectValueChanged(
            this,
            [this](double play) {
                m_playing = play > 0.0;
                updateRenderTimer();
                update();
            });
    m_pSlipEnabled->connectValueChanged(
            this,
            [this](double enabled) {
                m_slipEnabled = enabled > 0.0;
                update();
            });
    m_pVisualBpm->connectValueChanged(
            this,
            [this](double bpm) {
                m_visualBpm = bpm;
                refreshBpmText();
                update();
            });
    m_pRate->connectValueChanged(
            this,
            [this](double rate) {
                m_rate = rate;
                refreshTempoText();
                update();
            });
    m_pRateRange->connectValueChanged(
            this,
            [this](double range) {
                m_rateRange = range;
                refreshTempoText();
                refreshRangeText();
                update();
            });
    m_pRateDir->connectValueChanged(
            this,
            [this](double direction) {
                m_rateDir = direction;
                refreshTempoText();
                update();
            });
    m_pTrackColor->connectValueChanged(
            this,
            [this](double color) {
                m_trackColor = color;
                update();
            });

    m_pVisualPlayPos = VisualPlayPosition::getVisualPlayPosition(m_group);

    m_renderTimer.setInterval(kRenderIntervalMs);
    connect(&m_renderTimer,
            &QTimer::timeout,
            this,
            &WJogDisplay::slotRenderTimerTimeout);

    updateFonts();
}

WJogDisplay::~WJogDisplay() {
    releaseMouseScratch();
}

void WJogDisplay::setup(const QDomNode& node, const SkinContext& context) {
    Q_UNUSED(node);
    Q_UNUSED(context);

    m_jogTouch = m_pJogTouch->toBool();
    m_jogActive = m_pJogActive->toBool();
    m_scratching = m_pScratchEnable->toBool() || m_pScratch2Enable->toBool();
    m_playPosition = m_pPlayPosition->get();
    m_duration = m_pDuration->get();
    m_cuePoint = m_pCuePoint->get();
    m_trackSampleRate = m_pTrackSampleRate->get();
    m_trackLoaded = m_pTrackLoaded->toBool();
    m_playing = m_pPlay->toBool();
    m_slipEnabled = m_pSlipEnabled->toBool();
    m_visualBpm = m_pVisualBpm->get();
    m_rate = m_pRate->get();
    m_rateRange = m_pRateRange->get();
    m_rateDir = m_pRateDir->get();
    m_trackColor = m_pTrackColor->get();

    refreshBpmText();
    refreshTempoText();
    refreshRangeText();
    updateFonts();
    updateRenderTimer();
    update();
}

void WJogDisplay::setRingColor(const QColor& color) {
    if (m_ringColor == color) {
        return;
    }
    m_ringColor = color;
    emit ringColorChanged();
    update();
}

void WJogDisplay::setRingTrackColor(const QColor& color) {
    if (m_ringTrackColor == color) {
        return;
    }
    m_ringTrackColor = color;
    emit ringTrackColorChanged();
    update();
}

void WJogDisplay::setMarkerColor(const QColor& color) {
    if (m_markerColor == color) {
        return;
    }
    m_markerColor = color;
    emit markerColorChanged();
    update();
}

void WJogDisplay::setCueMarkerColor(const QColor& color) {
    if (m_cueMarkerColor == color) {
        return;
    }
    m_cueMarkerColor = color;
    emit cueMarkerColorChanged();
    update();
}

void WJogDisplay::setSlipColor(const QColor& color) {
    if (m_slipColor == color) {
        return;
    }
    m_slipColor = color;
    emit slipColorChanged();
    update();
}

void WJogDisplay::setTextColor(const QColor& color) {
    if (m_textColor == color) {
        return;
    }
    m_textColor = color;
    emit textColorChanged();
    update();
}

void WJogDisplay::setSubTextColor(const QColor& color) {
    if (m_subTextColor == color) {
        return;
    }
    m_subTextColor = color;
    emit subTextColorChanged();
    update();
}

void WJogDisplay::setDiscColor(const QColor& color) {
    if (m_discColor == color) {
        return;
    }
    m_discColor = color;
    emit discColorChanged();
    update();
}

void WJogDisplay::setRingWidth(int width) {
    m_ringWidthExplicit = true;
    const int clampedWidth = qMax(1, width);
    if (m_ringWidth == clampedWidth) {
        return;
    }
    m_ringWidth = clampedWidth;
    emit ringWidthChanged();
    update();
}

void WJogDisplay::setUseTrackColor(bool useTrackColor) {
    if (m_useTrackColor == useTrackColor) {
        return;
    }
    m_useTrackColor = useTrackColor;
    emit useTrackColorChanged();
    update();
}

void WJogDisplay::updateFonts() {
    const int side = qMax(1, qMin(width(), height()));
    const QFont baseFont = font();

    m_bpmIntegerFont = baseFont;
    m_bpmIntegerFont.setPixelSize(qMax(8, qRound(side * 0.149)));


    m_bpmDecimalFont = baseFont;
    m_bpmDecimalFont.setPixelSize(qMax(6, qRound(side * 0.092)));


    m_tempoFont = baseFont;
    m_tempoFont.setPixelSize(qMax(6, qRound(side * 0.073)));

    m_rangeFont = baseFont;
    m_rangeFont.setPixelSize(qMax(6, qRound(side * 0.075)));
}

void WJogDisplay::updateRenderTimer() {
    // When driven by the vsync render signal the fallback timer is not needed.
    const bool shouldRun = !m_vsyncDriven && (m_playing || m_jogActive || m_scratching || m_playPositionDirty) && isVisible();
    if (shouldRun == m_renderTimer.isActive()) {
        return;
    }
    if (shouldRun) {
        m_renderTimer.start();
    } else {
        m_renderTimer.stop();
    }
}

void WJogDisplay::refreshBpmText() {
    double bpm = m_visualBpm;
    if (!std::isfinite(bpm) || bpm < 0.0) {
        bpm = 0.0;
    }
    const QString bpmText = QString::number(bpm, 'f', 2);
    const int dot = bpmText.indexOf(QLatin1Char('.'));
    if (dot < 0) {
        m_bpmIntegerText = bpmText;
        m_bpmDecimalText = QStringLiteral(".00");
    } else {
        m_bpmIntegerText = bpmText.left(dot);
        m_bpmDecimalText = bpmText.mid(dot);
    }
}

void WJogDisplay::refreshTempoText() {
    double percentage = m_rate * m_rateRange * 100.0 * m_rateDir;
    if (!std::isfinite(percentage)) {
        percentage = 0.0;
    }
    // Match WNumberRate's rounding and sign handling.
    const double roundedPercentage = std::round(percentage * 10.0) / 10.0;
    // rekordbox: "0.0%" at zero, "-3.0%" / "+3.0%" otherwise.
    const QString sign = roundedPercentage < 0.0 ? QStringLiteral("-")
            : roundedPercentage > 0.0            ? QStringLiteral("+")
                                                 : QString();
    m_tempoText = QStringLiteral("%1%2%")
                          .arg(sign)
                          .arg(QString::number(std::abs(roundedPercentage), 'f', 1));
}

void WJogDisplay::refreshRangeText() {
    double range = m_rateRange * 100.0;
    if (!std::isfinite(range)) {
        range = 0.0;
    }
    m_rangeText = QStringLiteral("\u00b1%1").arg(qRound(range));
}

QColor WJogDisplay::progressColor() const {
    if (m_useTrackColor && m_trackColor >= 0.0) {
        const auto colorCode = static_cast<mixxx::RgbColor::code_t>(m_trackColor);
        if (mixxx::RgbColor::isValidCode(colorCode)) {
            return mixxx::RgbColor::toQColor(mixxx::RgbColor(colorCode));
        }
    }
    return m_ringColor;
}

void WJogDisplay::slotRenderVSync(VSyncThread* pVSyncThread) {
    if (!m_vsyncDriven) {
        m_vsyncDriven = true;
        updateRenderTimer();
    }
    if (!(m_playing || m_jogActive || m_scratching || m_playPositionDirty) || !isVisible() || m_pVisualPlayPos.isNull() || pVSyncThread == nullptr) {
        return;
    }
    double playPos = m_playPosition;
    double slipPos = 0.0;
    // Interpolated position predicted for the next frame: smooth, unlike the
    // raw playposition control which only updates once per audio buffer.
    m_pVisualPlayPos->getPlaySlipAtNextVSync(pVSyncThread, &playPos, &slipPos);
    m_playPosition = playPos;
    m_slipPosition = slipPos;
    m_playPositionDirty = false;
    update();
}

void WJogDisplay::slotRenderTimerTimeout() {
    if (!(m_playing || m_jogActive || m_scratching || m_playPositionDirty)) {
        return;
    }
    m_playPosition = m_pPlayPosition->get();
    update();
}

void WJogDisplay::paintEvent(QPaintEvent* pEvent) {
    Q_UNUSED(pEvent);

    const int side = qMin(width(), height());
    if (side <= 0) {
        return;
    }

    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // Layout modelled on the rekordbox / CDJ jog display: a thick light ring
    // (the "platter") with a dark notch that spins at 33 1/3 rpm, a red square
    // marking the cue point, a thin blue inner ring (red in slip mode) and
    // BPM / tempo / elapsed / remaining in the black centre.
    const QPointF center(width() / 2.0, height() / 2.0);
    const qreal outerEdge = side / 2.0 - 1.0;
    // Proportions measured from rekordbox 7's on-screen jog (~216 px wide).
    const qreal ringWidth = m_ringWidthExplicit ? m_ringWidth : qMax<qreal>(2.0, side * 0.034);
    const qreal ringRadius = outerEdge - ringWidth / 2.0;
    const qreal gap = qMax<qreal>(2.0, side * 0.066);
    const qreal innerRingWidth = qMax<qreal>(1.0, side * 0.014);
    const qreal innerRingRadius = ringRadius - ringWidth / 2.0 - gap - innerRingWidth / 2.0;
    const qreal discRadius = innerRingRadius - innerRingWidth / 2.0;

    if (m_bezelColor.isValid()) {
        painter.setPen(QPen(m_bezelColor.lighter(130), 1));
        painter.setBrush(m_bezelColor);
        painter.drawEllipse(center, outerEdge, outerEdge);
    }
    // Black background disc behind everything inside the platter ring.
    painter.setPen(Qt::NoPen);
    painter.setBrush(m_discColor);
    painter.drawEllipse(center, ringRadius - ringWidth / 2.0, ringRadius - ringWidth / 2.0);

    const QRectF ringRect(center.x() - ringRadius,
            center.y() - ringRadius,
            ringRadius * 2.0,
            ringRadius * 2.0);

    // Platter ring.
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(m_trackLoaded ? m_ringTrackColor : m_ringTrackColor.darker(220),
            ringWidth,
            Qt::SolidLine,
            Qt::FlatCap));
    painter.drawEllipse(center, ringRadius, ringRadius);

    double elapsedSeconds = 0.0;
    if (m_trackLoaded && m_duration > 0.0) {
        elapsedSeconds = qBound(0.0, m_playPosition, 1.0) * m_duration;
    }
    // rekordbox: the notch sits at 2 o'clock (60 deg clockwise from 12) at the
    // start of the track and makes one lap per platter revolution
    // (1.8 s at 33 1/3 rpm). Every point in the track therefore has a fixed
    // angle on the ring; the notch passes a cue's angle exactly at the cue.
    const double degPerSecond = (m_platterRpm / 60.0) * 360.0;
    const double secondsPerLap = 60.0 / m_platterRpm;
    auto angleForSeconds = [&](double secs) {
        double a = std::fmod(60.0 + secs * degPerSecond, 360.0);
        return a < 0.0 ? a + 360.0 : a;
    };
    const double rotationDeg = angleForSeconds(elapsedSeconds);
    const double samplesPerSecond = m_trackSampleRate * 2.0; // engine stereo samples

    // Qt arcs: start angle counter-clockwise from 3 o'clock, 1/16 degree units.
    // Our angles: clockwise from 12. Draw clockwise spans as negative.
    auto drawClockwiseArc = [&](double fromDeg, double spanDeg, const QPen& pen) {
        painter.setPen(pen);
        painter.drawArc(ringRect,
                qRound((90.0 - fromDeg) * 16.0),
                qRound(-spanDeg * 16.0));
    };

    if (m_trackLoaded && samplesPerSecond > 0.0) {
        if (m_hotCueCountdown) {
            // HOT CUE COUNTDOWN: within 5 laps before the next hot cue a red arc
            // grows clockwise from the cue's angle (half at 2.5 laps, full ring
            // on the cue); after the cue it shrinks over 5 laps, ending at the
            // cue's angle. Upcoming cues take priority over passed ones.
            constexpr double kLaps = 5.0;
            const double window = kLaps * secondsPerLap;
            double bestAhead = -1.0;
            double bestBehind = -1.0;
            for (ControlProxy* pPos : m_pHotcuePositions) {
                const double pos = pPos ? pPos->get() : -1.0;
                if (pos < 0.0) {
                    continue;
                }
                const double cueSecs = pos / samplesPerSecond;
                const double delta = cueSecs - elapsedSeconds;
                if (delta >= 0.0 && delta <= window) {
                    if (bestAhead < 0.0 || cueSecs < bestAhead) {
                        bestAhead = cueSecs;
                    }
                } else if (delta < 0.0 && -delta <= window) {
                    if (bestBehind < 0.0 || cueSecs > bestBehind) {
                        bestBehind = cueSecs;
                    }
                }
            }
            const QPen redPen(m_cueMarkerColor, ringWidth * 0.62, Qt::SolidLine, Qt::FlatCap);
            if (bestAhead >= 0.0) {
                const double lapsLeft = (bestAhead - elapsedSeconds) / secondsPerLap;
                const double fill = qBound(0.0, 1.0 - lapsLeft / kLaps, 1.0);
                if (fill > 0.0) {
                    drawClockwiseArc(angleForSeconds(bestAhead), fill * 360.0, redPen);
                }
            } else if (bestBehind >= 0.0) {
                const double lapsPast = (elapsedSeconds - bestBehind) / secondsPerLap;
                const double fill = qBound(0.0, 1.0 - lapsPast / kLaps, 1.0);
                if (fill > 0.0) {
                    const double span = fill * 360.0;
                    drawClockwiseArc(angleForSeconds(bestBehind) - span, span, redPen);
                }
            }
        } else if (m_cuePoint >= 0.0) {
            // CURRENT CUE: static red square at the main cue's angle.
            const double cueDeg = angleForSeconds(m_cuePoint / samplesPerSecond);
            // rekordbox draws the cue as a red diamond sitting on the ring.
            const qreal sq = side * 0.048;
            const QPointF c = pointOnCircle(center, ringRadius, cueDeg);
            painter.save();
            painter.translate(c);
            painter.rotate(cueDeg + 45.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(m_cueMarkerColor);
            painter.drawRect(QRectF(-sq / 2.0, -sq / 2.0, sq, sq));
            painter.restore();
        }
    }

    if (m_trackLoaded) {
        // Spinning notch cut through the ring (about 16 degrees wide), drawn
        // last so it sits on top of the red countdown arc like in rekordbox.
        constexpr double kNotchDeg = 13.0;
        drawClockwiseArc(rotationDeg - kNotchDeg / 2.0, kNotchDeg, QPen(m_markerColor, ringWidth + 2.0, Qt::SolidLine, Qt::FlatCap));
    }

    // Thin inner ring: blue, red while slip is on.
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen((m_trackLoaded && m_slipEnabled) ? m_slipColor : progressColor(),
            innerRingWidth,
            Qt::SolidLine,
            Qt::FlatCap));
    painter.drawEllipse(center, innerRingRadius, innerRingRadius);
    if (m_slipEnabled && m_trackLoaded) {
        QColor ghost = m_slipColor;
        ghost.setAlpha(110);
        painter.setPen(QPen(ghost, qMax<qreal>(1, side * 0.012)));
        const double angle = angleForSeconds(m_slipPosition * m_duration);
        painter.drawLine(pointOnCircle(center, discRadius * 0.72, angle),
                pointOnCircle(center, innerRingRadius, angle));
    }
    if (m_jogTouch || m_mouseScratch) {
        QColor glow = progressColor();
        glow.setAlpha(80);
        painter.setPen(QPen(glow, ringWidth + 4));
        painter.drawEllipse(center, ringRadius, ringRadius);
        glow.setAlpha(200);
        painter.setPen(QPen(glow, 1.5));
        painter.drawEllipse(center, outerEdge - 1, outerEdge - 1);
    }

    if (m_seratoStyle) {
        // Serato's white vinyl face, with a radial position needle and a
        // separate track-progress arc. Position and scratch semantics stay shared.
        painter.setPen(QPen(QColor("#c4c8cc"), 1));
        painter.setBrush(Qt::white);
        painter.drawEllipse(center, outerEdge - 3, outerEdge - 3);
        painter.setBrush(Qt::NoBrush);
        drawClockwiseArc(0, qBound(0.0, m_playPosition, 1.0) * 360,
                QPen(progressColor(), 3));
        painter.setPen(QPen(QColor("#111111"), 4, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(pointOnCircle(center, discRadius * 0.72, rotationDeg),
                pointOnCircle(center, outerEdge - 6, rotationDeg));
        painter.setPen(QPen(QColor("#ffd22e"), 4));
        painter.drawPoint(pointOnCircle(center, outerEdge - 5, 0));
    }
    // ---- Centre text ----
    const qreal lineGap = side * 0.13;
    // Use a fixed advance for every digit, including proportional system fonts.
    const auto tabular = [&](const QPointF& origin, const QString& text) {
        const QFontMetricsF fm(painter.font());
        const qreal cell = fm.horizontalAdvance(QLatin1Char('0'));
        for (int i = 0; i < text.size(); ++i) {
            const QString ch(text[i]);
            painter.drawText(origin + QPointF(i * cell +
                    (cell - fm.horizontalAdvance(ch))/2, 0), ch);
        }
    };
    // BPM: big integer + smaller decimals, centred.
    const qreal bpmBaseline = center.y() + side * 0.01;
    const QFontMetricsF bpmIntegerMetrics(m_bpmIntegerFont);
    const QFontMetricsF bpmDecimalMetrics(m_bpmDecimalFont);
    const qreal bpmIntegerWidth = bpmIntegerMetrics.horizontalAdvance(QLatin1Char('0')) * m_bpmIntegerText.size();
    const qreal bpmDecimalWidth = bpmDecimalMetrics.horizontalAdvance(QLatin1Char('0')) * m_bpmDecimalText.size();
    const qreal bpmLeft = center.x() - (bpmIntegerWidth + bpmDecimalWidth) / 2.0;
    painter.setPen(m_seratoStyle ? QColor("#111111") : m_textColor);
    painter.setFont(m_bpmIntegerFont);
    tabular(QPointF(bpmLeft, bpmBaseline), m_bpmIntegerText);
    painter.setFont(m_bpmDecimalFont);
    tabular(QPointF(bpmLeft + bpmIntegerWidth, bpmBaseline), m_bpmDecimalText);

    // Tempo % (white) and range (grey) on one line.
    const qreal tempoBaseline = bpmBaseline + lineGap;
    const QString rangeText = QStringLiteral("  ") + m_rangeText;
    const QFontMetricsF tempoMetrics(m_tempoFont);
    const qreal tw = tempoMetrics.horizontalAdvance(QLatin1Char('0')) * m_tempoText.size();
    const qreal rw = tempoMetrics.horizontalAdvance(rangeText);
    const qreal tLeft = center.x() - (tw + rw) / 2.0;
    painter.setFont(m_tempoFont);
    painter.setPen(m_seratoStyle ? QColor("#111111") : m_textColor);
    tabular(QPointF(tLeft, tempoBaseline), m_tempoText);
    painter.setPen(m_seratoStyle ? QColor("#333333") : m_subTextColor);
    painter.drawText(QPointF(tLeft + tw, tempoBaseline), rangeText);

    // Elapsed (grey) and remaining (white), mm:ss.t like rekordbox.
    if (m_showTimes && m_trackLoaded && m_duration > 0.0) {
        auto fmt = [](double secs, bool negative) {
            secs = qMax(0.0, secs);
            const int tenths = static_cast<int>(secs * 10.0);
            const int m = tenths / 600;
            const int sec = (tenths / 10) % 60;
            const int t = tenths % 10;
            return QStringLiteral("%1%2:%3.%4")
                    .arg(negative ? QStringLiteral("-") : QString())
                    .arg(m, 2, 10, QChar('0'))
                    .arg(sec, 2, 10, QChar('0'))
                    .arg(t);
        };
        const QString elapsedText = fmt(elapsedSeconds, false);
        const QString remainText = fmt(m_duration - elapsedSeconds, true);
        painter.setFont(m_rangeFont);
        const QFontMetricsF tm(m_rangeFont);
        painter.setPen(m_seratoStyle ? QColor("#333333") : m_subTextColor);
        painter.drawText(QPointF(center.x() - tm.horizontalAdvance(elapsedText) / 2.0,
                                 tempoBaseline + lineGap),
                elapsedText);
        painter.setPen(m_seratoStyle ? QColor("#111111") : m_textColor);
        painter.drawText(QPointF(center.x() - tm.horizontalAdvance(remainText) / 2.0,
                                 tempoBaseline + lineGap * 2.0),
                remainText);
    }
}

void WJogDisplay::resizeEvent(QResizeEvent* pEvent) {
    QWidget::resizeEvent(pEvent);
    updateFonts();
}

void WJogDisplay::changeEvent(QEvent* pEvent) {
    QWidget::changeEvent(pEvent);
    if (pEvent->type() == QEvent::FontChange) {
        updateFonts();
    }
}

void WJogDisplay::showEvent(QShowEvent* pEvent) {
    QWidget::showEvent(pEvent);
    updateRenderTimer();
}

void WJogDisplay::hideEvent(QHideEvent* pEvent) {
    releaseMouseScratch();
    QWidget::hideEvent(pEvent);
    updateRenderTimer();
}

void WJogDisplay::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !m_trackLoaded) {
        return;
    }
    const double outerRadius = qMin(width(), height()) / 2.0;
    if (outerRadius <= 0.0) {
        return;
    }
    const QPointF pos = event->position();
    const QPointF offset = pos - QPointF(width() / 2.0, height() / 2.0);
    const double r = std::hypot(offset.x(), offset.y());
    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;

    m_mouseAngle = std::atan2(offset.y(), offset.x());
    m_lastMousePos = pos;
    m_lastMouseRadius = r;
    m_mouseTickRemainder = 0.0;
    m_mouseDown = true;
    m_mouseShift = shift;
    m_mouseScratch = r < 0.72 * outerRadius;
    m_mouseUsedCDJ = m_pCDJJog != nullptr && (!m_pCDJBypass || !m_pCDJBypass->toBool());

    const int64_t nowUs = mixxx::Time::elapsed().toIntegerMicros();
    m_lastMoveUs = nowUs;

    if (m_mouseUsedCDJ) {
        if (m_mouseScratch) {
            m_pCDJJog->enqueue(CDJJogController::TouchDown, 0, shift ? 1 : 0, nowUs);
        }
    } else if (m_mouseScratch && !shift) {
        m_pScratch2->set(0.0);
        m_pScratch2Enable->set(1.0);
    }
    update();
    event->accept();
}

void WJogDisplay::mouseMoveEvent(QMouseEvent* event) {
    if (!m_mouseDown) {
        return;
    }
    const double outerRadius = qMin(width(), height()) / 2.0;
    if (outerRadius <= 0.0) {
        return;
    }
    const QPointF pos = event->position();
    const QPointF offset = pos - QPointF(width() / 2.0, height() / 2.0);
    const double r = std::hypot(offset.x(), offset.y());
    const double angle = std::atan2(offset.y(), offset.x());

    // Circular angle tracking outside the center deadzone, with smooth horizontal
    // dx fallback near the center so dragging across the middle never spikes atan2.
    double deltaTicks = 0.0;
    if (r > 0.18 * outerRadius && m_lastMouseRadius > 0.18 * outerRadius) {
        const double deltaAngle = std::remainder(angle - m_mouseAngle, 2.0 * M_PI);
        deltaTicks = deltaAngle * (720.0 / (2.0 * M_PI));
    } else {
        const double dx = pos.x() - m_lastMousePos.x();
        deltaTicks = (dx / (M_PI * outerRadius)) * 720.0;
    }
    m_mouseAngle = angle;
    m_lastMousePos = pos;
    m_lastMouseRadius = r;

    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
    const int64_t nowUs = mixxx::Time::elapsed().toIntegerMicros();

    if (m_mouseUsedCDJ && m_pCDJJog) {
        m_mouseTickRemainder += deltaTicks;
        const int wholeTicks = static_cast<int>(std::trunc(m_mouseTickRemainder));
        if (wholeTicks != 0) {
            m_mouseTickRemainder -= wholeTicks;
            const int16_t ticks = static_cast<int16_t>(std::clamp(wholeTicks, -32768, 32767));
            const CDJJogController::Kind kind = shift
                    ? CDJJogController::ShiftSearch
                    : (m_mouseScratch ? CDJJogController::PlatterTurn : CDJJogController::RimTurn);
            m_pCDJJog->enqueue(kind, ticks, 0, nowUs);
        }
    } else {
        if (shift) {
            m_pJog->set(deltaTicks * 0.5);
        } else if (m_mouseScratch) {
            if (!m_pScratch2Enable->toBool()) {
                m_pScratch2Enable->set(1.0);
            }
            const double dt = std::max(0.004, (nowUs - m_lastMoveUs) * 1e-6);
            const double rate = std::clamp((deltaTicks / 400.0) / dt, -32.0, 32.0);
            m_pScratch2->set(rate);
            m_scratch2IdleTimer.start();
        } else {
            m_pJog->set(deltaTicks * 0.07);
        }
    }
    m_lastMoveUs = nowUs;
    event->accept();
}

void WJogDisplay::releaseMouseScratch() {
    if (!m_mouseDown) {
        return;
    }
    m_scratch2IdleTimer.stop();
    if (m_mouseUsedCDJ) {
        if (m_mouseScratch && m_pCDJJog) {
            m_pCDJJog->enqueue(
                    CDJJogController::TouchUp, 0, 0, mixxx::Time::elapsed().toIntegerMicros());
        }
    } else if (m_mouseScratch || m_pScratch2Enable->toBool()) {
        m_pScratch2->set(0.0);
        m_pScratch2Enable->set(0.0);
    }
    m_mouseDown = false;
    m_mouseScratch = false;
    m_mouseUsedCDJ = false;
    m_mouseShift = false;
    m_mouseTickRemainder = 0.0;
    update();
}

void WJogDisplay::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        releaseMouseScratch();
        event->accept();
    }
}

void WJogDisplay::wheelEvent(QWheelEvent* event) {
    if (!m_trackLoaded) {
        return;
    }
    const bool shift = (event->modifiers() & Qt::ShiftModifier) != 0;
    const bool useCDJ = m_pCDJJog != nullptr && (!m_pCDJBypass || !m_pCDJBypass->toBool());
    if (useCDJ) {
        const double deltaTicks = event->pixelDelta().isNull()
                ? (event->angleDelta().y() / 120.0) * 6.0
                : event->pixelDelta().y() * 0.5;
        m_wheelTickRemainder += deltaTicks;
        const int wholeTicks = static_cast<int>(std::trunc(m_wheelTickRemainder));
        if (wholeTicks != 0) {
            m_wheelTickRemainder -= wholeTicks;
            const int16_t ticks = static_cast<int16_t>(std::clamp(wholeTicks, -32768, 32767));
            m_pCDJJog->enqueue(shift ? CDJJogController::ShiftSearch : CDJJogController::RimTurn,
                    ticks,
                    0,
                    mixxx::Time::elapsed().toIntegerMicros());
        }
    } else {
        const double ticks = event->pixelDelta().isNull()
                ? event->angleDelta().y() / 120.0
                : event->pixelDelta().y() / 40.0;
        m_pJog->set(ticks * (shift ? 8.0 : 1.0));
    }
    event->accept();
}
