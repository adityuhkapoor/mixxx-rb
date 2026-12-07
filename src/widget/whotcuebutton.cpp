#include "widget/whotcuebutton.h"

#include <QMouseEvent>
#include <QPainter>
#include <QStyleOption>
#include <QStylePainter>

#include "mixer/playerinfo.h"
#include "moc_whotcuebutton.cpp"
#include "track/track.h"
#include "widget/controlwidgetconnection.h"

namespace {
constexpr int kDefaultDimBrightThreshold = 127;
} // namespace

WHotcueButton::WHotcueButton(const QString& group, QWidget* pParent)
        : WPushButton(pParent),
          m_group(group),
          m_hotcue(Cue::kNoHotCue),
          m_hoverCueColor(false),
          m_pCoColor(nullptr),
          m_cueColorDimThreshold(kDefaultDimBrightThreshold),
          m_bCueColorDimmed(false),
          m_bCueColorIsLight(false),
          m_bCueColorIsDark(false) {
}

void WHotcueButton::setup(const QDomNode& node, const SkinContext& context) {
    // Setup parent class.
    WPushButton::setup(node, context);

    bool ok;
    int hotcue = context.selectInt(node, QStringLiteral("Hotcue"), &ok);
    if (ok && hotcue > 0) {
        m_hotcue = hotcue - 1;
    } else {
        SKIN_WARNING(node,
                context,
                QStringLiteral("Hotcue index '%1' invalid")
                        .arg(context.selectString(node, QStringLiteral("Hotcue"))));
    }

    bool okay;
    m_cueColorDimThreshold = context.selectInt(node, QStringLiteral("DimBrightThreshold"), &okay);
    if (!okay) {
        m_cueColorDimThreshold = kDefaultDimBrightThreshold;
    }

    m_hoverCueColor = context.selectBool(node, QStringLiteral("Hover"), false);

    const QString displayModeStr =
            context.selectString(node, QStringLiteral("DisplayMode")).trimmed().toLower();
    if (displayModeStr == QStringLiteral("rekordbox_row")) {
        m_displayMode = DisplayMode::RekordboxRow;
    } else if (displayModeStr == QStringLiteral("rekordbox_pad")) {
        m_displayMode = DisplayMode::RekordboxPad;
    } else if (displayModeStr == QStringLiteral("serato_pad")) {
        m_displayMode = DisplayMode::SeratoPad;
    } else if (context.selectBool(node, QStringLiteral("RekordboxRowStyle"), false)) {
        m_displayMode = DisplayMode::RekordboxRow;
    } else if (context.selectBool(node, QStringLiteral("RekordboxStyle"), false)) {
        m_displayMode = DisplayMode::RekordboxPad;
    } else {
        m_displayMode = DisplayMode::Default;
    }

    m_pCueMenuPopup = make_parented<WCueMenuPopup>(context.getConfig(), this);
    ColorPaletteSettings colorPaletteSettings(context.getConfig());
    auto colorPalette = colorPaletteSettings.getHotcueColorPalette();
    m_pCueMenuPopup->setColorPalette(colorPalette);

    setFocusPolicy(Qt::NoFocus);

    m_pCoColor = make_parented<ControlProxy>(
            createConfigKey(QStringLiteral("color")),
            this,
            ControlFlag::NoAssertIfMissing);
    m_pCoColor->connectValueChanged(this, &WHotcueButton::slotColorChanged);
    slotColorChanged(m_pCoColor->get());

    m_pCoType = make_parented<ControlProxy>(
            createConfigKey(QStringLiteral("type")),
            this,
            ControlFlag::NoAssertIfMissing);
    m_pCoType->connectValueChanged(this, &WHotcueButton::slotTypeChanged);
    slotTypeChanged(m_pCoType->get());

    if (m_displayMode != DisplayMode::Default) {
        m_pCoPosition = make_parented<ControlProxy>(
                createConfigKey(QStringLiteral("position")),
                this,
                ControlFlag::NoAssertIfMissing);
        m_pCoPosition->connectValueChanged(this, [this](double) { update(); });
        m_pCoSampleRate = make_parented<ControlProxy>(
                ConfigKey(m_group, QStringLiteral("track_samplerate")),
                this,
                ControlFlag::NoAssertIfMissing);
        m_pCoSampleRate->connectValueChanged(this, [this](double) { update(); });
    }

    auto* pLeftConnection = new ControlParameterWidgetConnection(
            this,
            getLeftClickConfigKey(), // "activate"
            nullptr,
            ControlParameterWidgetConnection::DIR_FROM_WIDGET,
            ControlParameterWidgetConnection::EMIT_ON_PRESS_AND_RELEASE);
    addLeftConnection(pLeftConnection);

    auto* pDisplayConnection = new ControlParameterWidgetConnection(
            this,
            createConfigKey(QStringLiteral("status")),
            nullptr,
            ControlParameterWidgetConnection::DIR_TO_WIDGET,
            ControlParameterWidgetConnection::EMIT_NEVER);
    addConnection(pDisplayConnection);
    setDisplayConnection(pDisplayConnection);

    QDomNode con = context.selectNode(node, QStringLiteral("Connection"));
    if (!con.isNull()) {
        SKIN_WARNING(node, context, QStringLiteral("Additional Connections are not allowed"));
    }
}

void WHotcueButton::mousePressEvent(QMouseEvent* e) {
    const bool rightClick = e->button() == Qt::RightButton;
    if (rightClick) {
        if (isPressed()) {
            // Discard right clicks when already left clicked.
            // Otherwise the pop up menu receives the release event and the
            // button stucks in the pressed stage.
            return;
        }
        if (readDisplayValue()) {
            // hot cue is set
            TrackPointer pTrack = PlayerInfo::instance().getTrackInfo(m_group);
            if (!pTrack) {
                return;
            }

            CuePointer pHotCue;
            const QList<CuePointer> cueList = pTrack->getCuePoints();
            for (const auto& pCue : cueList) {
                if (pCue->getHotCue() == m_hotcue) {
                    pHotCue = pCue;
                    break;
                }
            }
            if (!pHotCue) {
                return;
            }
            if (e->modifiers().testFlag(Qt::ShiftModifier)) {
                pTrack->removeCue(pHotCue);
                return;
            }
            m_pCueMenuPopup->setTrackCueGroup(pTrack, pHotCue, m_group);
            // use the bottom left corner as starting point for popup
            m_pCueMenuPopup->popup(mapToGlobal(QPoint(0, height())));
        }
        return;
    }

    // Pass all other press events to the base class.
    WPushButton::mousePressEvent(e);
}

void WHotcueButton::mouseReleaseEvent(QMouseEvent* e) {
    const bool rightClick = e->button() == Qt::RightButton;
    if (rightClick) {
        // Don't handle stray release events
        return;
    }
    WPushButton::mouseReleaseEvent(e);
}

ConfigKey WHotcueButton::createConfigKey(const QString& name) {
    ConfigKey key;
    key.group = m_group;
    // Add one to hotcue so that we don't have a hotcue_0
    key.item = QStringLiteral("hotcue_") + QString::number(m_hotcue + 1) + QChar('_') + name;
    return key;
}

void WHotcueButton::slotColorChanged(double color) {
    VERIFY_OR_DEBUG_ASSERT(color >= 0 && color <= 0xFFFFFF) {
        return;
    }
    QColor cueColor = QColor::fromRgb(static_cast<QRgb>(color));
    m_bCueColorDimmed = Color::isDimColorCustom(cueColor, m_cueColorDimThreshold);
    m_cueColor = cueColor;
    if (m_displayMode != DisplayMode::Default) {
        // Pad/row stays dark; the colour is drawn as a chip/bar in paintEvent().
        restyleAndRepaint();
        return;
    }

    QString style =
            QStringLiteral(
                    "WWidget[displayValue=\"1\"], "
                    "WWidget[displayValue=\"2\"] { background-color: ") +
            cueColor.name() +
            QStringLiteral("; }");

    if (m_hoverCueColor) {
        style +=
                QStringLiteral(
                        "WWidget[displayValue=\"1\"]:hover, "
                        "WWidget[displayValue=\"2\"]:hover { background-color: ") +
                cueColor.lighter(m_bCueColorDimmed ? 120 : 80).name() +
                QStringLiteral("; }");
    }

    setStyleSheet(style);
    restyleAndRepaint();
}

void WHotcueButton::slotTypeChanged(double type) {
    switch (static_cast<mixxx::CueType>(static_cast<int>(type))) {
    case mixxx::CueType::Invalid:
        m_type = QLatin1String("");
        break;
    case mixxx::CueType::HotCue:
        m_type = QStringLiteral("hotcue");
        break;
    case mixxx::CueType::MainCue:
        m_type = QStringLiteral("maincue");
        break;
    case mixxx::CueType::Beat:
        m_type = QStringLiteral("beat");
        break;
    case mixxx::CueType::Loop:
        m_type = QStringLiteral("loop");
        break;
    case mixxx::CueType::Jump:
        m_type = QStringLiteral("jump");
        break;
    case mixxx::CueType::Intro:
        m_type = QStringLiteral("intro");
        break;
    case mixxx::CueType::Outro:
        m_type = QStringLiteral("outro");
        break;
    case mixxx::CueType::N60dBSound:
        m_type = QStringLiteral("n60dbsound");
        break;
    default:
        DEBUG_ASSERT(!"Unknown cue type!");
        m_type = QLatin1String("");
    }
    restyleAndRepaint();
}

void WHotcueButton::restyleAndRepaint() {
    if (readDisplayValue()) {
        // Adjust properties for Qss file
        m_bCueColorIsLight = !m_bCueColorDimmed;
        m_bCueColorIsDark = m_bCueColorDimmed;
    } else {
        // We are now at the background set by qss.
        // Since we don't know the color reset both
        m_bCueColorIsLight = false;
        m_bCueColorIsDark = false;
    }
    WPushButton::restyleAndRepaint();
}

void WHotcueButton::paintEvent(QPaintEvent* e) {
    if (m_displayMode == DisplayMode::Default) {
        WPushButton::paintEvent(e);
        return;
    }
    QStyleOption option;
    option.initFrom(this);
    QStylePainter p(this);
    p.drawPrimitive(QStyle::PE_Widget, option);
    p.setRenderHint(QPainter::Antialiasing, true);

    const bool isSet = readDisplayValue() > 0;
    const QString letter = QString(QChar('A' + (m_hotcue % 26)));

    if (m_displayMode == DisplayMode::SeratoPad) {
        const QColor accent = isSet && m_cueColor.isValid() ? m_cueColor : QColor("#343b44");
        p.fillRect(rect().adjusted(2, 2, -2, -2), QColor("#22262c"));
        p.fillRect(QRect(2, height() - 18, width() - 4, 16), accent);
        p.setPen(isSet ? Qt::white : QColor("#78818c"));
        QString text = isSet ? letter : QStringLiteral("+");
        const auto track = PlayerInfo::instance().getTrackInfo(m_group);
        if (isSet && track) {
            for (const auto& cue : track->getCuePoints()) {
                if (cue->getHotCue() == m_hotcue && !cue->getLabel().isEmpty()) {
                    text = cue->getLabel();
                    break;
                }
            }
        }
        p.drawText(rect().adjusted(7, 4, -5, -20), Qt::AlignTop | Qt::AlignLeft,
                QFontMetrics(font()).elidedText(text, Qt::ElideRight, qMax(10, width() - 14)));
        return;
    }

    if (m_displayMode == DisplayMode::RekordboxRow) {
        // Rekordbox 7 horizontal cue strip row: dark #151515/#181818 strip with
        // hairline bottom divider, left square colored letter chip (A..H), and
        // mm:ss timestamp + optional label when set.
        const bool hovered = option.state.testFlag(QStyle::State_MouseOver);
        const QColor bg = hovered ? QColor(0x21, 0x21, 0x21)
                                  : (isSet ? QColor(0x19, 0x19, 0x19) : QColor(0x14, 0x14, 0x14));
        p.fillRect(rect(), bg);
        // Subtle horizontal bottom hairline separating the 4 cue rows cleanly
        p.setPen(QColor(0x28, 0x28, 0x28));
        p.drawLine(0, height() - 1, width() - 1, height() - 1);
        p.setPen(QColor(0x22, 0x22, 0x22));
        p.drawLine(width() - 1, 0, width() - 1, height() - 1);

        QFont f = font();
        f.setPixelSize(11);
        f.setWeight(QFont::Normal);
        const int chipSize = qBound(13, height() - 8, 16);
        const int chipX = 6;
        const int chipY = (height() - chipSize) / 2;
        const QRectF chipRect(chipX, chipY, chipSize, chipSize);

        if (!isSet) {
            p.setPen(QColor(0x6E, 0x6E, 0x6E));
            p.setFont(f);
            p.drawText(chipRect, Qt::AlignCenter, letter);
            return;
        }

        // Set hotcue: colored square chip + bold letter
        const QColor chipColor = m_cueColor.isValid() ? m_cueColor : QColor(0xE5, 0x49, 0x6B);
        p.setPen(Qt::NoPen);
        p.setBrush(chipColor);
        p.drawRoundedRect(chipRect, 2.0, 2.0);

        p.setPen((m_bCueColorDimmed || chipColor.lightness() < 165) ? Qt::white : QColor(0x10, 0x10, 0x10));
        QFont bf = f;
        bf.setPixelSize(10);
        bf.setWeight(QFont::Bold);
        p.setFont(bf);
        p.drawText(chipRect, Qt::AlignCenter, letter);

        // Timestamp mm:ss right of chip
        int textX = chipX + chipSize + 7;
        const double pos = m_pCoPosition ? m_pCoPosition->get() : -1.0;
        const double rate = m_pCoSampleRate ? m_pCoSampleRate->get() : 0.0;
        if (pos >= 0.0 && rate > 0.0) {
            const int secs = qMax(0, static_cast<int>(pos / (rate * 2.0)));
            const QString timeStr = QStringLiteral("%1:%2")
                                            .arg(secs / 60, 2, 10, QLatin1Char('0'))
                                            .arg(secs % 60, 2, 10, QLatin1Char('0'));
            p.setFont(f);
            p.setPen(QColor(0xDC, 0xDC, 0xDC));
            const QRect timeRect(textX, 0, qMax(36, width() - textX - 4), height());
            p.drawText(timeRect, Qt::AlignVCenter | Qt::AlignLeft, timeStr);
            textX += QFontMetrics(f).horizontalAdvance(timeStr) + 8;
        }

        // Optional cue label after timestamp
        if (textX < width() - 16) {
            const auto track = PlayerInfo::instance().getTrackInfo(m_group);
            if (track) {
                for (const auto& cue : track->getCuePoints()) {
                    if (cue->getHotCue() == m_hotcue && !cue->getLabel().isEmpty()) {
                        p.setFont(f);
                        p.setPen(QColor(0x98, 0x98, 0x98));
                        const QString elided = QFontMetrics(f).elidedText(
                                cue->getLabel(), Qt::ElideRight, width() - textX - 6);
                        p.drawText(QRect(textX, 0, width() - textX - 6, height()),
                                Qt::AlignVCenter | Qt::AlignLeft,
                                elided);
                        break;
                    }
                }
            }
        }
        return;
    }

    // DisplayMode::RekordboxPad (legacy pad layout for LateNightRB compatibility)
    p.fillRect(rect(), QColor("#101010"));
    p.fillRect(QRect(0, 0, 3, height()), isSet && m_cueColor.isValid()
                    ? m_cueColor : QColor("#282828"));
    // rekordbox draws pad letters in Arial Regular; ignore inherited bold.
    QFont f = font();
    f.setWeight(QFont::Normal);
    const QFontMetricsF fm(f);
    const qreal pad = 6.0;
    if (!isSet) {
        p.setPen(palette().color(QPalette::WindowText));
        p.setFont(f);
        p.drawText(QPointF(pad + 2.0, pad + fm.ascent()), letter);
        return;
    }
    // Cue-coloured badge with the letter.
    const qreal badge = qRound(fm.height() + 2.0);
    const QRectF badgeRect(pad, pad, badge, badge);
    p.setPen(Qt::NoPen);
    p.setBrush(m_cueColor.isValid() ? m_cueColor : QColor(0xe5, 0x33, 0x6a));
    p.drawRect(badgeRect);
    p.setPen(m_bCueColorDimmed ? Qt::white : Qt::black);
    if (!m_bCueColorDimmed && m_cueColor.lightness() < 170) {
        p.setPen(Qt::white);
    }
    QFont bf = f;
    bf.setWeight(QFont::Bold);
    p.setFont(bf);
    p.drawText(badgeRect, Qt::AlignCenter, letter);

    // Cue time below the badge, MM:SS.
    const double pos = m_pCoPosition ? m_pCoPosition->get() : -1.0;
    const double rate = m_pCoSampleRate ? m_pCoSampleRate->get() : 0.0;
    if (pos >= 0.0 && rate > 0.0) {
        const int secs = static_cast<int>(pos / (rate * 2.0));
        const QString t = QStringLiteral("%1:%2")
                                  .arg(secs / 60, 2, 10, QLatin1Char('0'))
                                  .arg(secs % 60, 2, 10, QLatin1Char('0'));
        QFont tf = f;
        tf.setPixelSize(qMax(9, qRound(fm.height() * 1.05)));
        tf.setBold(false);
        p.setFont(tf);
        p.setPen(Qt::white);
        p.drawText(rect().adjusted(6, 0, -6, -4), Qt::AlignBottom | Qt::AlignRight, t);
    }
}
