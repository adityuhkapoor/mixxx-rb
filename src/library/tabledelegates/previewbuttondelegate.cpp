#include "library/tabledelegates/previewbuttondelegate.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QPushButton>
#include <QStyleOptionButton>
#include <algorithm>
#include <cmath>

#include "control/controlproxy.h"
#include "mixer/playerinfo.h"
#include "mixer/playermanager.h"
#include "moc_previewbuttondelegate.cpp"
#include "track/globaltrackcache.h"
#include "track/track.h"
#include "util/painterscope.h"
#include "waveform/waveform.h"
#include "widget/wlibrarytableview.h"

namespace {

constexpr int kPreviewDeckIndex = 0;
constexpr int kWaveformCacheCapacity = 256;
constexpr int kCompactColumnThreshold = 34;
constexpr int kPlayBadgeHitWidth = 15;

const QString kPreviewDeckGroup = PlayerManager::groupForPreviewDeck(kPreviewDeckIndex);

inline TrackModel* trackModel(QTableView* pTableView) {
    VERIFY_OR_DEBUG_ASSERT(pTableView) {
        return nullptr;
    }
    return dynamic_cast<TrackModel*>(pTableView->model());
}

QPixmap renderRealMiniWaveform(
        const ConstWaveformPointer& pWaveform,
        int width,
        int height) {
    QPixmap pixmap(width, height);
    pixmap.fill(Qt::transparent);

    const int dataSize = std::min(pWaveform->getDataSize(), pWaveform->getCompletion());
    const int numFrames = dataSize / 2;
    if (numFrames <= 0 || width <= 0 || height <= 0) {
        return pixmap;
    }

    QPainter p(&pixmap);
    // Rekordbox 7 3-Band palette: deep blue lows, warm amber mids, crisp ice-white highs
    const QColor lowColor(0x1E, 0x72, 0xFF);
    const QColor midColor(0xF5, 0xA6, 0x23);
    const QColor highColor(0xE8, 0xF0, 0xFF);
    const int yBottom = height - 1;

    for (int x = 0; x < width; ++x) {
        const int startFrame = (x * numFrames) / width;
        const int endFrame = std::min(
                numFrames,
                std::max(startFrame + 1, ((x + 1) * numFrames) / width));

        unsigned char maxLow = 0;
        unsigned char maxMid = 0;
        unsigned char maxHigh = 0;
        for (int f = startFrame; f < endFrame; ++f) {
            const int i = f * 2;
            maxLow = std::max(maxLow, std::max(pWaveform->getLow(i), pWaveform->getLow(i + 1)));
            maxMid = std::max(maxMid, std::max(pWaveform->getMid(i), pWaveform->getMid(i + 1)));
            maxHigh = std::max(maxHigh, std::max(pWaveform->getHigh(i), pWaveform->getHigh(i + 1)));
        }

        const float low = static_cast<float>(maxLow) * 0.45f;
        const float mid = static_cast<float>(maxMid) * 0.36f;
        const float high = static_cast<float>(maxHigh) * 0.24f;
        const float sum = low + mid + high;
        if (sum <= 0.0f) {
            continue;
        }
        const float all = std::min(255.0f, sum * 1.70f);
        const int hAll = std::clamp(
                static_cast<int>(std::lround((all / 255.0f) * static_cast<float>(height))),
                1,
                height);
        const int hLowMid = std::clamp(
                static_cast<int>(std::lround(static_cast<float>(hAll) * (low + mid) / sum)),
                0,
                hAll);
        const int hLow = std::clamp(
                static_cast<int>(std::lround(static_cast<float>(hAll) * low / sum)),
                0,
                hLowMid);

        p.setPen(highColor);
        p.drawLine(x, yBottom - hAll + 1, x, yBottom);
        if (hLowMid > 0) {
            p.setPen(midColor);
            p.drawLine(x, yBottom - hLowMid + 1, x, yBottom);
        }
        if (hLow > 0) {
            p.setPen(lowColor);
            p.drawLine(x, yBottom - hLow + 1, x, yBottom);
        }
    }

    return pixmap;
}

QPixmap renderPlaceholderMiniWaveform(
        quint32 seed,
        int width,
        int height) {
    QPixmap pixmap(width, height);
    pixmap.fill(Qt::transparent);
    if (width <= 0 || height <= 0) {
        return pixmap;
    }

    QPainter p(&pixmap);
    // Muted translucent Rekordbox 3-band palette for unanalyzed/uncached tracks
    const QColor lowColor(0x1E, 0x72, 0xFF, 115);
    const QColor midColor(0xF5, 0xA6, 0x23, 105);
    const QColor highColor(0xD8, 0xE6, 0xF8, 95);
    const int yBottom = height - 1;

    quint32 state = seed * 2654435761u + 1013904223u;
    for (int x = 0; x < width; ++x) {
        // Leave 1px breathing room every other bar when very wide, dense when narrow
        if (width >= 48 && (x % 2) == 1) {
            continue;
        }
        state = state * 1664525u + 1013904223u;
        const float randNorm = static_cast<float>((state >> 16) & 0xFFu) / 255.0f;
        const float pos = width > 1
                ? static_cast<float>(x) / static_cast<float>(width - 1)
                : 0.5f;

        // Smooth track-shaped energy envelope (intro -> body -> breakdown -> drop -> outro)
        float env = 0.25f + 0.55f * std::sin(pos * 3.14159265f);
        if (pos > 0.38f && pos < 0.50f) {
            env *= 0.62f;
        }
        const float amp = std::clamp(env * (0.45f + 0.55f * randNorm), 0.12f, 0.85f);
        const int hAll = std::clamp(
                static_cast<int>(std::lround(amp * static_cast<float>(height))),
                1,
                height);
        const int hLowMid = std::max(1, (hAll * 72) / 100);
        const int hLow = std::max(1, (hAll * 42) / 100);

        p.setPen(highColor);
        p.drawLine(x, yBottom - hAll + 1, x, yBottom);
        p.setPen(midColor);
        p.drawLine(x, yBottom - hLowMid + 1, x, yBottom);
        p.setPen(lowColor);
        p.drawLine(x, yBottom - hLow + 1, x, yBottom);
    }

    return pixmap;
}

void drawPlayPauseBadge(
        QPainter* painter,
        const QRect& innerRect,
        bool isPlaying,
        bool isHovered,
        bool centered) {
    const int badgeSize = std::min(12, std::max(8, innerRect.height() - 2));
    const int badgeX = centered
            ? innerRect.left() + (innerRect.width() - badgeSize) / 2
            : innerRect.left() + 1;
    const int badgeY = innerRect.top() + (innerRect.height() - badgeSize) / 2;
    const QRectF badgeRect(
            static_cast<qreal>(badgeX),
            static_cast<qreal>(badgeY),
            static_cast<qreal>(badgeSize),
            static_cast<qreal>(badgeSize));

    QPainterPath pill;
    pill.addRoundedRect(badgeRect, 2.0, 2.0);
    painter->fillPath(
            pill,
            isPlaying ? QColor(12, 24, 42, 215) : QColor(12, 16, 22, isHovered ? 205 : 170));

    painter->setPen(Qt::NoPen);
    if (isPlaying) {
        painter->setBrush(QColor(0x38, 0x98, 0xFF));
        const qreal barW = std::max<qreal>(1.8, badgeRect.width() * 0.20);
        const qreal barH = badgeRect.height() * 0.56;
        const qreal gap = std::max<qreal>(1.6, badgeRect.width() * 0.16);
        const qreal topY = badgeRect.center().y() - barH * 0.5;
        const qreal leftX = badgeRect.center().x() - gap * 0.5 - barW;
        const qreal rightX = badgeRect.center().x() + gap * 0.5;
        painter->drawRect(QRectF(leftX, topY, barW, barH));
        painter->drawRect(QRectF(rightX, topY, barW, barH));
    } else {
        painter->setBrush(isHovered ? QColor(0xFF, 0xFF, 0xFF) : QColor(0xB8, 0xC8, 0xDA));
        const qreal triH = badgeRect.height() * 0.56;
        const qreal triW = badgeRect.width() * 0.48;
        const qreal cx = badgeRect.center().x() + 0.5;
        const qreal cy = badgeRect.center().y();
        QPolygonF tri;
        tri << QPointF(cx - triW * 0.45, cy - triH * 0.5)
            << QPointF(cx + triW * 0.55, cy)
            << QPointF(cx - triW * 0.45, cy + triH * 0.5);
        painter->drawPolygon(tri);
    }
}

} // namespace

LibraryPreviewButton::LibraryPreviewButton(
        QWidget* parent,
        const PreviewButtonDelegate* pDelegate,
        const QModelIndex& index)
        : QPushButton(parent),
          m_pDelegate(pDelegate),
          m_index(index),
          m_hoverX(-1),
          m_scrubbing(false),
          m_playButtonPressed(false) {
    setObjectName("LibraryPreviewButton");
    setMouseTracking(true);
    setCursor(Qt::PointingHandCursor);
}

void LibraryPreviewButton::paint(QPainter* painter) {
    QStyleOptionButton option;
    initStyleOption(&option);
    auto* pStyle = style();
    if (pStyle) {
        pStyle->drawControl(QStyle::CE_PushButton, &option, painter, this);
    }
}

double LibraryPreviewButton::fractionForX(double x) const {
    const QRect inner = rect().adjusted(3, 3, -3, -3);
    if (inner.width() <= 1) {
        return 0.0;
    }
    const double rel = (x - static_cast<double>(inner.left())) /
            static_cast<double>(inner.width() - 1);
    return std::clamp(rel, 0.0, 1.0);
}

void LibraryPreviewButton::paintEvent(QPaintEvent* event) {
    Q_UNUSED(event);
    if (m_pDelegate && m_index.isValid()) {
        QPainter painter(this);
        m_pDelegate->paintMiniWaveform(&painter, rect(), m_index, true, m_hoverX);
        return;
    }
    QPushButton::paintEvent(event);
}

void LibraryPreviewButton::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) {
        QPushButton::mousePressEvent(event);
        return;
    }

#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const double posX = event->position().x();
#else
    const double posX = static_cast<double>(event->pos().x());
#endif
    m_hoverX = static_cast<int>(std::lround(posX));

    const bool isCurrentlyPlaying = m_pDelegate && m_index.isValid() &&
            m_pDelegate->isTrackLoadedInPreviewDeckAndPlaying(m_index);

    // If the track is already playing and the user clicks the compact pause badge
    // (or clicks a narrow column), pause on release unless they start dragging to scrub.
    if (isCurrentlyPlaying &&
            (width() < kCompactColumnThreshold || posX <= static_cast<double>(kPlayBadgeHitWidth))) {
        m_playButtonPressed = true;
        m_scrubbing = false;
        event->accept();
        update();
        return;
    }

    m_playButtonPressed = false;
    m_scrubbing = true;
    emit scrubRequested(fractionForX(posX), false);
    event->accept();
    update();
}

void LibraryPreviewButton::mouseMoveEvent(QMouseEvent* event) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const double posX = event->position().x();
#else
    const double posX = static_cast<double>(event->pos().x());
#endif
    const int xInt = static_cast<int>(std::lround(posX));

    if (m_playButtonPressed && (event->buttons() & Qt::LeftButton)) {
        // Transition into scrub mode if the user drags horizontally from the badge
        if (std::abs(xInt - m_hoverX) >= 3) {
            m_playButtonPressed = false;
            m_scrubbing = true;
        }
    }

    m_hoverX = xInt;
    if (m_scrubbing && (event->buttons() & Qt::LeftButton)) {
        emit scrubRequested(fractionForX(posX), true);
    }
    event->accept();
    update();
}

void LibraryPreviewButton::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        if (m_playButtonPressed) {
            m_playButtonPressed = false;
            emit togglePlayPauseRequested();
        }
        m_scrubbing = false;
        event->accept();
        update();
        return;
    }
    QPushButton::mouseReleaseEvent(event);
}

void LibraryPreviewButton::leaveEvent(QEvent* event) {
    m_hoverX = -1;
    m_scrubbing = false;
    m_playButtonPressed = false;
    update();
    QPushButton::leaveEvent(event);
}

PreviewButtonDelegate::PreviewButtonDelegate(
        WLibraryTableView* parent,
        int column)
        : TableItemDelegate(parent),
          m_column(column),
          m_pPreviewDeckPlay(make_parented<ControlProxy>(
                  kPreviewDeckGroup, QStringLiteral("play"), this)),
          m_pPreviewDeckPlayPosition(make_parented<ControlProxy>(
                  kPreviewDeckGroup, QStringLiteral("playposition"), this)),
          m_pGuiTick50ms(make_parented<ControlProxy>(
                  QStringLiteral("[App]"), QStringLiteral("gui_tick_50ms_period_s"), this)),
          m_pCueGotoAndPlay(kPreviewDeckGroup, QStringLiteral("cue_gotoandplay")),
          m_pButton(make_parented<LibraryPreviewButton>(parent)),
          m_pendingSeekFraction(-1.0),
          m_waveformPixmapCache(kWaveformCacheCapacity) {
    DEBUG_ASSERT(m_column >= 0);

    m_pPreviewDeckPlay->connectValueChanged(
            this,
            &PreviewButtonDelegate::previewDeckPlayChanged);
    m_pGuiTick50ms->connectValueChanged(
            this,
            &PreviewButtonDelegate::slotGuiTick50ms);

    connect(&PlayerInfo::instance(),
            &PlayerInfo::trackChanged,
            this,
            &PreviewButtonDelegate::slotPreviewDeckTrackChanged);

    // This assumes that the parent is/inherits WLibraryTableView
    connect(this,
            &PreviewButtonDelegate::loadTrackToPlayer,
            parent,
            &WLibraryTableView::loadTrackToPlayer);

    // The button needs to be parented to receive the parent styles.
    m_pButton->setCheckable(true);
    m_pButton->setChecked(false);

    // We need to hide the button that it is not painted by the QObject tree
    m_pButton->hide();

    connect(m_pTableView,
            &QTableView::entered,
            this,
            &PreviewButtonDelegate::cellEntered);
}

PreviewButtonDelegate::~PreviewButtonDelegate() = default;

bool PreviewButtonDelegate::isPreviewDeckPlaying() const {
    DEBUG_ASSERT(m_pPreviewDeckPlay);
    return m_pPreviewDeckPlay->toBool();
}

bool PreviewButtonDelegate::isTrackLoadedInPreviewDeck(
        const QModelIndex& index) const {
    DEBUG_ASSERT(index.isValid());
    DEBUG_ASSERT(index.column() == m_column);
    const QVariant previewData = index.data();
    if (previewData.isNull() || !previewData.canConvert<bool>()) {
        return false;
    }
    return previewData.toBool();
}

void PreviewButtonDelegate::repaintPreviewColumn() const {
    if (!m_pTableView || !m_pTableView->viewport()) {
        return;
    }
    const int colX = m_pTableView->columnViewportPosition(m_column);
    const int colW = m_pTableView->columnWidth(m_column);
    if (colW > 0) {
        m_pTableView->viewport()->update(
                QRect(colX, 0, colW, m_pTableView->viewport()->height()));
    } else {
        m_pTableView->viewport()->update();
    }
    if (m_currentEditedCellIndex.isValid()) {
        if (QWidget* pEditor = m_pTableView->indexWidget(m_currentEditedCellIndex)) {
            pEditor->update();
        }
    }
}

void PreviewButtonDelegate::paintMiniWaveform(
        QPainter* painter,
        const QRect& rect,
        const QModelIndex& index,
        bool isHovered,
        int hoverX) const {
    if (!painter || !index.isValid() || rect.width() < 8 || rect.height() < 6) {
        return;
    }

    PainterScope scope(painter);
    painter->setRenderHint(QPainter::Antialiasing, true);

    const bool isLoaded = isTrackLoadedInPreviewDeck(index);
    const bool isPlaying = isLoaded && isPreviewDeckPlaying();

    // Rekordbox 7 mini-waveform well
    const QRectF wellRect = QRectF(rect).adjusted(1.5, 2.0, -1.5, -2.0);
    if (wellRect.width() < 4.0 || wellRect.height() < 4.0) {
        return;
    }

    QPainterPath wellPath;
    wellPath.addRoundedRect(wellRect, 2.0, 2.0);

    const QColor bgColor = isPlaying
            ? QColor(14, 24, 38, 235)
            : (isHovered ? QColor(18, 25, 35, 230) : QColor(12, 16, 22, 215));
    const QColor borderColor = isPlaying
            ? QColor(0x38, 0x98, 0xFF, 210)
            : (isHovered ? QColor(0x38, 0x98, 0xFF, 145) : QColor(0x28, 0x31, 0x3E, 185));

    painter->fillPath(wellPath, bgColor);
    painter->setBrush(Qt::NoBrush);
    painter->setPen(QPen(borderColor, 1.0));
    painter->drawPath(wellPath);

    const QRect inner = rect.adjusted(3, 3, -3, -3);
    if (inner.width() <= 0 || inner.height() <= 0) {
        return;
    }

    // Subtle baseline
    painter->fillRect(
            inner.left(),
            inner.bottom(),
            inner.width(),
            1,
            QColor(255, 255, 255, 22));

    // Look up cached track overview waveform without blocking the UI thread
    TrackPointer pTrack;
    TrackId trackId;
    if (isLoaded) {
        pTrack = PlayerInfo::instance().getTrackInfo(kPreviewDeckGroup);
        if (pTrack) {
            trackId = pTrack->getId();
        }
    }
    if (!pTrack) {
        TrackModel* const pTrackModel = trackModel(m_pTableView);
        if (pTrackModel) {
            trackId = pTrackModel->getTrackId(index);
            if (trackId.isValid()) {
                pTrack = GlobalTrackCacheLocker().lookupTrackById(trackId);
            }
        }
    }

    ConstWaveformPointer pWaveform = pTrack ? pTrack->getWaveformSummary() : ConstWaveformPointer();
    const bool hasRealWaveform = pWaveform &&
            pWaveform->getDataSize() >= 2 &&
            pWaveform->getCompletion() > 0;

    QString cacheKey;
    const quint32 seed = trackId.isValid()
            ? static_cast<quint32>(trackId.hash())
            : static_cast<quint32>(index.row() + 1);
    if (hasRealWaveform) {
        cacheKey = QStringLiteral("w_%1_%2x%3_%4")
                           .arg(trackId.toString())
                           .arg(inner.width())
                           .arg(inner.height())
                           .arg(pWaveform->getCompletion());
    } else {
        cacheKey = QStringLiteral("p_%1_%2x%3")
                           .arg(seed % 64u)
                           .arg(inner.width())
                           .arg(inner.height());
    }

    QPixmap* pCachedPixmap = m_waveformPixmapCache.object(cacheKey);
    if (!pCachedPixmap) {
        QPixmap rendered = hasRealWaveform
                ? renderRealMiniWaveform(pWaveform, inner.width(), inner.height())
                : renderPlaceholderMiniWaveform(
                          seed,
                          inner.width(),
                          inner.height());
        pCachedPixmap = new QPixmap(std::move(rendered));
        m_waveformPixmapCache.insert(cacheKey, pCachedPixmap, 1);
    }

    painter->drawPixmap(inner.topLeft(), *pCachedPixmap);

    // Live playhead & played progress tint when loaded in [PreviewDeck1]
    if (isLoaded) {
        const double playPos = std::clamp(m_pPreviewDeckPlayPosition->get(), 0.0, 1.0);
        const int playX = inner.left() +
                static_cast<int>(std::lround(
                        playPos * static_cast<double>(std::max(0, inner.width() - 1))));

        const int playedW = playX - inner.left();
        if (playedW > 0) {
            painter->fillRect(
                    inner.left(),
                    inner.top(),
                    playedW,
                    inner.height(),
                    QColor(0x38, 0x98, 0xFF, isPlaying ? 46 : 26));
        }

        if (isPlaying) {
            // Crisp red/white live playhead line
            painter->fillRect(
                    playX - 1,
                    inner.top(),
                    3,
                    inner.height(),
                    QColor(0xFF, 0x3B, 0x30, 190));
            painter->fillRect(
                    playX,
                    inner.top(),
                    1,
                    inner.height(),
                    QColor(0xFF, 0xFF, 0xFF));
        } else {
            painter->fillRect(
                    playX,
                    inner.top(),
                    1,
                    inner.height(),
                    QColor(0x38, 0x98, 0xFF, 220));
        }
    }

    // Hover scrub guide line
    if (isHovered && hoverX >= inner.left() && hoverX <= inner.right()) {
        painter->fillRect(
                hoverX,
                inner.top(),
                1,
                inner.height(),
                QColor(0xFF, 0xFF, 0xFF, 175));
    }

    // Play/pause glyph badge (always visible when playing, hovered, or compact width)
    const bool isCompact = rect.width() < kCompactColumnThreshold;
    if (isPlaying || isHovered || isCompact) {
        drawPlayPauseBadge(painter, inner, isPlaying, isHovered, isCompact);
    }
}

QWidget* PreviewButtonDelegate::createEditor(QWidget* parent,
                                             const QStyleOptionViewItem& option,
                                             const QModelIndex& index) const {
    Q_UNUSED(option);
    auto* btn = new LibraryPreviewButton(parent, this, index);
    // Prevent being focused by Tab key or emulated Tab sent by library controls
    // Avoids a Tab loop caused by setLibraryFocus() when the mouse pointer
    // is above the button (Prev.btn > Table > Prev.btn > ...) and also
    // keeps the table focus border when the hovered button's row is selected
    btn->setFocusPolicy(Qt::NoFocus);
    btn->setCheckable(true);
    btn->setChecked(isTrackLoadedInPreviewDeckAndPlaying(index));
    connect(btn,
            &LibraryPreviewButton::scrubRequested,
            this,
            &PreviewButtonDelegate::slotScrubRequested);
    connect(btn,
            &LibraryPreviewButton::togglePlayPauseRequested,
            this,
            &PreviewButtonDelegate::buttonClicked);
    connect(this,
            &PreviewButtonDelegate::buttonSetChecked,
            btn,
            &QPushButton::setChecked);
    return btn;
}

void PreviewButtonDelegate::setEditorData(QWidget* editor,
                                          const QModelIndex& index) const {
    Q_UNUSED(editor);
    Q_UNUSED(index);
}

void PreviewButtonDelegate::setModelData(QWidget* editor,
                                         QAbstractItemModel* model,
                                         const QModelIndex& index) const {
    Q_UNUSED(editor);
    Q_UNUSED(model);
    Q_UNUSED(index);
}

void PreviewButtonDelegate::paintItem(QPainter* painter,
                                      const QStyleOptionViewItem& option,
                                      const QModelIndex& index) const {
    paintItemBackground(painter, option, index);

    // Let the editor paint in this case
    if (index == m_currentEditedCellIndex) {
        return;
    }

    paintMiniWaveform(painter, option.rect, index, false, -1);
}

void PreviewButtonDelegate::updateEditorGeometry(QWidget* editor,
                                                 const QStyleOptionViewItem& option,
                                                 const QModelIndex& index) const {
    Q_UNUSED(index);
    editor->setGeometry(option.rect);
}

QSize PreviewButtonDelegate::sizeHint(const QStyleOptionViewItem& option,
                                      const QModelIndex& index) const {
    Q_UNUSED(option);
    Q_UNUSED(index);
    return QSize(96, 20);
}

void PreviewButtonDelegate::cellEntered(const QModelIndex& index) {
    VERIFY_OR_DEBUG_ASSERT(index.isValid()) {
        return;
    }
    // Ignore signal if the edited cell index didn't change.
    // Receiving this signal for the same cell again could happen
    // if no other cell has been entered between those events.
    // https://github.com/mixxxdj/mixxx/issues/10418
    if (index == m_currentEditedCellIndex) {
        return;
    }
    // Close the editor when leaving the currently edited cell
    if (m_currentEditedCellIndex.isValid()) {
        m_pTableView->closePersistentEditor(m_currentEditedCellIndex);
        m_currentEditedCellIndex = QModelIndex();
    }
    // Only open a new editor for preview column cells, but not any
    // other cells
    if (index.column() != m_column) {
        return;
    }
    m_pTableView->openPersistentEditor(index);
    m_currentEditedCellIndex = index;
}

void PreviewButtonDelegate::buttonClicked() {
    VERIFY_OR_DEBUG_ASSERT(m_currentEditedCellIndex.isValid()) {
        return;
    }
    TrackModel* const pTrackModel = trackModel(m_pTableView);
    VERIFY_OR_DEBUG_ASSERT(pTrackModel) {
        return;
    }

    TrackPointer pOldTrack = PlayerInfo::instance().getTrackInfo(kPreviewDeckGroup);

    bool startedPlaying = false;
    TrackPointer pTrack = pTrackModel->getTrack(m_currentEditedCellIndex);
    if (pTrack && pTrack != pOldTrack) {
        // Load to preview deck and start playing
        m_pendingSeekFraction = -1.0;
        m_pendingSeekTrackId = TrackId();
        emit loadTrackToPlayer(pTrack, kPreviewDeckGroup, true);
        startedPlaying = true;
    } else if (pTrack == pOldTrack && !isPreviewDeckPlaying()) {
        // Since the Preview deck might be hidden, starting at the main cue
        // is a predictable behavior.
        m_pCueGotoAndPlay.set(1.0);
        startedPlaying = true;
    } else {
        m_pPreviewDeckPlay->set(0.0);
    }
    // If we start previewing also select the track (the table view didn't receive the click)
    if (startedPlaying) {
        m_pTableView->selectRow(m_currentEditedCellIndex.row());
    }
    repaintPreviewColumn();
}

void PreviewButtonDelegate::slotScrubRequested(double fraction, bool isDrag) {
    if (!m_currentEditedCellIndex.isValid()) {
        return;
    }
    TrackModel* const pTrackModel = trackModel(m_pTableView);
    VERIFY_OR_DEBUG_ASSERT(pTrackModel) {
        return;
    }

    const double clampedFrac = std::clamp(fraction, 0.0, 1.0);
    TrackPointer pTrack = pTrackModel->getTrack(m_currentEditedCellIndex);
    if (!pTrack) {
        return;
    }

    TrackPointer pOldTrack = PlayerInfo::instance().getTrackInfo(kPreviewDeckGroup);
    if (pTrack != pOldTrack) {
        m_pendingSeekFraction = clampedFrac;
        m_pendingSeekTrackId = pTrack->getId();
        if (!isDrag) {
            emit loadTrackToPlayer(pTrack, kPreviewDeckGroup, true);
            m_pTableView->selectRow(m_currentEditedCellIndex.row());
        }
    } else {
        m_pendingSeekFraction = -1.0;
        m_pendingSeekTrackId = TrackId();
        m_pPreviewDeckPlayPosition->set(clampedFrac);
        if (!isPreviewDeckPlaying()) {
            m_pPreviewDeckPlay->set(1.0);
        }
        if (!isDrag) {
            m_pTableView->selectRow(m_currentEditedCellIndex.row());
        }
    }
    repaintPreviewColumn();
}

void PreviewButtonDelegate::slotPreviewDeckTrackChanged(
        const QString& group,
        TrackPointer pNewTrack,
        TrackPointer pOldTrack) {
    Q_UNUSED(pOldTrack);
    if (group != kPreviewDeckGroup) {
        return;
    }
    if (pNewTrack && m_pendingSeekFraction >= 0.0) {
        if (!m_pendingSeekTrackId.isValid() ||
                pNewTrack->getId() == m_pendingSeekTrackId) {
            m_pPreviewDeckPlayPosition->set(m_pendingSeekFraction);
            m_pPreviewDeckPlay->set(1.0);
            m_pendingSeekFraction = -1.0;
            m_pendingSeekTrackId = TrackId();
        }
    }
    repaintPreviewColumn();
}

void PreviewButtonDelegate::slotGuiTick50ms(double /*unused*/) {
    if (!isPreviewDeckPlaying()) {
        return;
    }
    if (!m_pTableView || !m_pTableView->isVisible()) {
        return;
    }
    repaintPreviewColumn();
}

void PreviewButtonDelegate::previewDeckPlayChanged(double v) {
    repaintPreviewColumn();
    if (!m_currentEditedCellIndex.isValid()) {
        return;
    }
    TrackModel* const pTrackModel = trackModel(m_pTableView);
    VERIFY_OR_DEBUG_ASSERT(pTrackModel) {
        return;
    }
    TrackPointer pPreviewTrack = PlayerInfo::instance().getTrackInfo(kPreviewDeckGroup);
    TrackPointer pTrack = pTrackModel->getTrack(m_currentEditedCellIndex);
    if (pTrack && pTrack == pPreviewTrack) {
        emit buttonSetChecked(v > 0.0);
    }
}
