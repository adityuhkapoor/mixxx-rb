#include "util/dnd.h"

#include <QApplication>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QWidget>
#include <algorithm>
#include <cmath>

#include "control/controlobject.h"
#include "library/parser.h"
#include "mixer/playermanager.h"
#include "preferences/dialog/dlgprefdeck.h"
#include "sources/soundsourceproxy.h"
#include "track/track.h"

namespace {

constexpr int kDragGhostWidth = 340;
constexpr int kDragGhostHeight = 24;

QPixmap createDragRowPixmap(
        const QString& title,
        const QString& artist,
        const QString& bpmText,
        int extraTrackCount,
        QWidget* pDragSource) {
    if (title.isEmpty() && artist.isEmpty() && bpmText.isEmpty() && extraTrackCount <= 0) {
        return QPixmap();
    }

    qreal dpr = 2.0;
    if (pDragSource && pDragSource->devicePixelRatioF() > dpr) {
        dpr = pDragSource->devicePixelRatioF();
    }

    QPixmap pixmap(
            static_cast<int>(std::lround(static_cast<qreal>(kDragGhostWidth) * dpr)),
            static_cast<int>(std::lround(static_cast<qreal>(kDragGhostHeight) * dpr)));
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // Translucent dark Rekordbox 7 drag-row surface with subtle #3898FF border.
    const QRectF bgRect(
            0.5,
            0.5,
            static_cast<qreal>(kDragGhostWidth) - 1.0,
            static_cast<qreal>(kDragGhostHeight) - 1.0);
    QPainterPath bgPath;
    bgPath.addRoundedRect(bgRect, 3.0, 3.0);
    painter.fillPath(bgPath, QColor(24, 34, 48, 215));
    painter.setPen(QPen(QColor(0x38, 0x98, 0xFF, 225), 1.0));
    painter.drawPath(bgPath);

    // Left accent bar
    QPainterPath accentPath;
    accentPath.addRoundedRect(
            QRectF(2.5, 4.0, 2.5, static_cast<qreal>(kDragGhostHeight) - 8.0),
            1.0,
            1.0);
    painter.fillPath(accentPath, QColor(0x38, 0x98, 0xFF, 235));

    int rightEdge = kDragGhostWidth - 8;

    // Multi-track count pill (+N) on far right
    if (extraTrackCount > 0) {
        QFont badgeFont = pDragSource ? pDragSource->font() : QApplication::font();
        badgeFont.setPixelSize(10);
        badgeFont.setWeight(QFont::DemiBold);
        const QFontMetrics badgeFm(badgeFont);
        const QString badgeText = QStringLiteral("+%1").arg(extraTrackCount);
        const int badgeW = badgeFm.horizontalAdvance(badgeText) + 10;
        const int badgeH = 15;
        const QRectF badgeRect(
                static_cast<qreal>(rightEdge - badgeW),
                static_cast<qreal>(kDragGhostHeight - badgeH) * 0.5,
                static_cast<qreal>(badgeW),
                static_cast<qreal>(badgeH));
        QPainterPath badgePath;
        badgePath.addRoundedRect(badgeRect, 3.0, 3.0);
        painter.fillPath(badgePath, QColor(0x38, 0x98, 0xFF, 220));
        painter.setFont(badgeFont);
        painter.setPen(QColor(0xFF, 0xFF, 0xFF));
        painter.drawText(badgeRect, Qt::AlignCenter, badgeText);
        rightEdge -= badgeW + 6;
    }

    // Right-aligned BPM readout
    if (!bpmText.isEmpty()) {
        QFont bpmFont = pDragSource ? pDragSource->font() : QApplication::font();
        bpmFont.setPixelSize(10);
        bpmFont.setWeight(QFont::Medium);
        const QFontMetrics bpmFm(bpmFont);
        const int bpmW = bpmFm.horizontalAdvance(bpmText) + 2;
        const QRect bpmRect(rightEdge - bpmW, 0, bpmW, kDragGhostHeight);
        painter.setFont(bpmFont);
        painter.setPen(QColor(0x8C, 0xC8, 0xFF));
        painter.drawText(bpmRect, Qt::AlignRight | Qt::AlignVCenter, bpmText);
        rightEdge -= bpmW + 8;
    }

    const int leftEdge = 10;
    const int availW = rightEdge - leftEdge;
    if (availW > 8) {
        QFont titleFont = pDragSource ? pDragSource->font() : QApplication::font();
        titleFont.setPixelSize(11);
        titleFont.setWeight(QFont::DemiBold);
        const QFontMetrics titleFm(titleFont);

        const QString displayTitle = title.isEmpty() ? artist : title;
        const QString displayArtist = title.isEmpty() ? QString() : artist;

        if (!displayArtist.isEmpty() && availW > 96) {
            const int fullTitleW = titleFm.horizontalAdvance(displayTitle);
            const int maxTitleW = std::min(fullTitleW, (availW * 58) / 100);
            const QString elidedTitle =
                    titleFm.elidedText(displayTitle, Qt::ElideRight, maxTitleW);
            const int drawnTitleW = titleFm.horizontalAdvance(elidedTitle);

            painter.setFont(titleFont);
            painter.setPen(QColor(0xFF, 0xFF, 0xFF));
            painter.drawText(
                    QRect(leftEdge, 0, drawnTitleW + 2, kDragGhostHeight),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    elidedTitle);

            const int artistLeft = leftEdge + drawnTitleW + 6;
            const int artistAvailW = rightEdge - artistLeft;
            if (artistAvailW > 18) {
                QFont artistFont = titleFont;
                artistFont.setPixelSize(10);
                artistFont.setWeight(QFont::Normal);
                const QFontMetrics artistFm(artistFont);
                const QString artistWithSep = QStringLiteral("· ") + displayArtist;
                const QString elidedArtist =
                        artistFm.elidedText(artistWithSep, Qt::ElideRight, artistAvailW);
                painter.setFont(artistFont);
                painter.setPen(QColor(0x98, 0xA8, 0xBC));
                painter.drawText(
                        QRect(artistLeft, 0, artistAvailW, kDragGhostHeight),
                        Qt::AlignLeft | Qt::AlignVCenter,
                        elidedArtist);
            }
        } else {
            const QString elidedTitle =
                    titleFm.elidedText(displayTitle, Qt::ElideRight, availW);
            painter.setFont(titleFont);
            painter.setPen(QColor(0xFF, 0xFF, 0xFF));
            painter.drawText(
                    QRect(leftEdge, 0, availW, kDragGhostHeight),
                    Qt::AlignLeft | Qt::AlignVCenter,
                    elidedTitle);
        }
    }

    return pixmap;
}

QDrag* dragUrls(
        const QList<QUrl>& trackUrls,
        QWidget* pDragSource,
        const QString& sourceIdentifier,
        const QPixmap& dragPixmap = QPixmap()) {
    if (trackUrls.isEmpty()) {
        return nullptr;
    }

    QMimeData* mimeData = new QMimeData();
    mimeData->setUrls(trackUrls);
    mimeData->setText(sourceIdentifier);

    QDrag* drag = new QDrag(pDragSource);
    drag->setMimeData(mimeData);
    if (!dragPixmap.isNull()) {
        drag->setPixmap(dragPixmap);
        const qreal dpr = dragPixmap.devicePixelRatio() > 0.0
                ? dragPixmap.devicePixelRatio()
                : 1.0;
        const int logicalHeight = static_cast<int>(
                std::lround(static_cast<qreal>(dragPixmap.height()) / dpr));
        drag->setHotSpot(QPoint(16, logicalHeight / 2));
    } else {
        drag->setPixmap(QPixmap(":/images/library/ic_library_drag_and_drop.svg"));
    }
    drag->exec(Qt::CopyAction);

    return drag;
}

bool addFileToList(
        mixxx::FileInfo fileInfo,
        QList<mixxx::FileInfo>* fileInfos) {
    if (!fileInfo.checkFileExists()) {
        return false;
    }

    // Filter out invalid URLs (eg. files that aren't supported audio
    // filetypes, etc.)
    if (!SoundSourceProxy::isFileSupported(fileInfo)) {
        return false;
    }

    fileInfos->append(std::move(fileInfo));
    return true;
}

QList<mixxx::FileInfo> dropEventFiles(
        const QMimeData& mimeData,
        const QString& sourceIdentifier,
        bool firstOnly,
        bool acceptPlaylists) {
    qDebug() << "dropEventFiles()" << mimeData.hasUrls() << mimeData.urls();
    qDebug() << "mimeData.hasText()" << mimeData.hasText() << mimeData.text();

    if (!mimeData.hasUrls() ||
            (mimeData.hasText() && mimeData.text() == sourceIdentifier)) {
        return {};
    }

    return DragAndDropHelper::supportedTracksFromUrls(
            mimeData.urls(),
            firstOnly,
            acceptPlaylists);
}

// Allow loading to a player if the player isn't playing
// or the settings allow interrupting a playing player.
bool allowLoadToPlayer(
        const QString& group,
        UserSettingsPointer pConfig) {
    // Always allow loads to preview decks
    if (PlayerManager::isPreviewDeckGroup(group)) {
        return true;
    }

    // Allow if deck is not playing
    if (ControlObject::get(ConfigKey(group, "play")) <= 0.0) {
        return true;
    }

    bool allowLoadTrackIntoPlayingDeck = false;
    if (pConfig->exists(kConfigKeyLoadWhenDeckPlaying)) {
        int loadWhenDeckPlaying =
                pConfig->getValueString(kConfigKeyLoadWhenDeckPlaying).toInt();
        switch (static_cast<LoadWhenDeckPlaying>(loadWhenDeckPlaying)) {
        case LoadWhenDeckPlaying::Allow:
        case LoadWhenDeckPlaying::AllowButStopDeck:
            allowLoadTrackIntoPlayingDeck = true;
            break;
        case LoadWhenDeckPlaying::Reject:
            break;
        }
    } else {
        // support older version of this flag
        allowLoadTrackIntoPlayingDeck =
                pConfig->getValue<bool>(kConfigKeyAllowTrackLoadToPlayingDeck);
    }
    return allowLoadTrackIntoPlayingDeck;
}

// Helper function for DragAndDropHelper::mousePressed and DragAndDropHelper::mouseMoveInitiatesDrag
bool mouseMoveInitiatesDragHelper(QMouseEvent* pEvent, bool isPress) {
    if (pEvent->buttons() != Qt::LeftButton) {
        return false;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const qreal x = pEvent->position().x();
    const qreal y = pEvent->position().y();
#else
    const qreal x = pEvent->x();
    const qreal y = pEvent->y();
#endif

    static qreal pressX{};
    static qreal pressY{};

    if (isPress) {
        pressX = x;
        pressY = y;
        return false;
    }

    const qreal threshold = static_cast<qreal>(QApplication::startDragDistance());
    // X and Y distance since press
    const qreal dx = x - pressX;
    const qreal dy = y - pressY;

    // Check if the distance surpasses the threshold. Per Pythagoras Theorem:
    // distance = sqrt(dx^2 + dy^2)
    // We can avoid the sqrt by squaring the threshold.

    return dx * dx + dy * dy >= threshold * threshold;
}

} // anonymous namespace

//static
QList<mixxx::FileInfo> DragAndDropHelper::supportedTracksFromUrls(
        const QList<QUrl>& urls,
        bool firstOnly,
        bool acceptPlaylists) {
    QList<mixxx::FileInfo> fileInfos;
    for (const QUrl& url : urls) {
        // XXX: Possible WTF alert - Previously we thought we needed
        // toString() here but what you actually want in any case when
        // converting a QUrl to a file system path is
        // QUrl::toLocalFile(). This is the second time we have flip-flopped
        // on this, but I think toLocalFile() should work in any
        // case. toString() absolutely does not work when you pass the
        // result to a (this comment was never finished by the original
        // author).
        QString file(url.toLocalFile());

        // If the file is on a network share, try just converting the URL to
        // a string...
        if (file.isEmpty()) {
            file = url.toString();
        }

        if (file.isEmpty()) {
            continue;
        }

        if (acceptPlaylists && Parser::isPlaylistFilenameSupported(file)) {
            const QList<QString> track_list = Parser::parse(file);
            for (const auto& playlistFile : track_list) {
                addFileToList(mixxx::FileInfo(playlistFile), &fileInfos);
            }
        } else {
            addFileToList(mixxx::FileInfo::fromQUrl(url), &fileInfos);
        }

        if (firstOnly && !fileInfos.isEmpty()) {
            break;
        }
    }

    return fileInfos;
}

//static
bool DragAndDropHelper::allowDeckCloneAttempt(
        const QDropEvent& event,
        const QString& group) {
    // only allow clones to decks
    if (!PlayerManager::isDeckGroup(group, nullptr)) {
        return false;
    }

    // forbid clone if shift is pressed
#if QT_VERSION >= QT_VERSION_CHECK(6, 0, 0)
    const auto modifiers = event.modifiers();
#else
    const auto modifiers = event.keyboardModifiers();
#endif
    if (modifiers.testFlag(Qt::ShiftModifier)) {
        return false;
    }

    if (!event.mimeData()->hasText() ||
            // prevent cloning to ourself
            event.mimeData()->text() == group ||
            // only allow clone from decks
            !PlayerManager::isDeckGroup(event.mimeData()->text(), nullptr)) {
        return false;
    }

    return true;
}

// static
void DragAndDropHelper::mousePressed(QMouseEvent* pEvent) {
    mouseMoveInitiatesDragHelper(pEvent, true);
}

// static
bool DragAndDropHelper::mouseMoveInitiatesDrag(QMouseEvent* pEvent) {
    return mouseMoveInitiatesDragHelper(pEvent, false);
}

//static
bool DragAndDropHelper::dragEnterAccept(
        const QMimeData& mimeData,
        const QString& sourceIdentifier,
        bool firstOnly,
        bool acceptPlaylists) {
    // TODO(XXX): This operation blocks the UI when many
    // files are selected!
    const auto files = dropEventFiles(mimeData, sourceIdentifier, firstOnly, acceptPlaylists);
    return !files.isEmpty();
}

//static
QDrag* DragAndDropHelper::dragTrack(
        TrackPointer pTrack,
        QWidget* pDragSource,
        const QString& sourceIdentifier) {
    if (!pTrack) {
        return nullptr;
    }
    QList<QUrl> trackUrls;
    trackUrls.append(pTrack->getFileInfo().toQUrl());

    QString title = pTrack->getTitle().trimmed();
    if (title.isEmpty()) {
        const QFileInfo fi(pTrack->getFileInfo().location());
        title = fi.completeBaseName();
        if (title.isEmpty()) {
            title = fi.fileName();
        }
    }
    const QString artist = pTrack->getArtist().trimmed();
    const double bpm = pTrack->getBpm();
    const QString bpmText = bpm > 0.0 ? QString::number(bpm, 'f', 1) : QString();

    const QPixmap ghostPixmap = createDragRowPixmap(
            title,
            artist,
            bpmText,
            0,
            pDragSource);
    return dragUrls(trackUrls, pDragSource, sourceIdentifier, ghostPixmap);
}

//static
QDrag* DragAndDropHelper::dragTrackLocations(
        const QList<QString>& locations,
        QWidget* pDragSource,
        const QString& sourceIdentifier) {
    QList<QUrl> trackUrls;
    for (const QString& location : locations) {
        trackUrls.append(mixxx::FileInfo(location).toQUrl());
    }

    QString title;
    QString artist;
    QString bpmText;
    if (pDragSource) {
        title = pDragSource->property("_rbDragTitle").toString().trimmed();
        artist = pDragSource->property("_rbDragArtist").toString().trimmed();
        bpmText = pDragSource->property("_rbDragBpm").toString().trimmed();
    }
    if (title.isEmpty() && !locations.isEmpty()) {
        const QFileInfo fi(locations.first());
        title = fi.completeBaseName();
        if (title.isEmpty()) {
            title = fi.fileName();
        }
    }
    const int extraCount = locations.size() > 1
            ? static_cast<int>(locations.size()) - 1
            : 0;
    const QPixmap ghostPixmap = createDragRowPixmap(
            title,
            artist,
            bpmText,
            extraCount,
            pDragSource);
    return dragUrls(trackUrls, pDragSource, sourceIdentifier, ghostPixmap);
}

//static
void DragAndDropHelper::handleTrackDragEnterEvent(
        QDragEnterEvent* pEvent,
        const QString& group,
        UserSettingsPointer pConfig) {
    if (allowLoadToPlayer(group, pConfig) &&
            dragEnterAccept(*pEvent->mimeData(), group, true, false)) {
        pEvent->acceptProposedAction();
        ControlObject::set(ConfigKey(group, "track_drag_hover"), 1.0);
    } else {
        qDebug() << "Ignoring drag enter event, loading not allowed";
        pEvent->ignore();
    }
}

//static
void DragAndDropHelper::handleTrackDragLeaveEvent(const QString& group) {
    ControlObject::set(ConfigKey(group, "track_drag_hover"), 0.0);
}

//static
void DragAndDropHelper::handleTrackDropEvent(
        QDropEvent* pEvent,
        TrackDropTarget& target,
        const QString& group,
        UserSettingsPointer pConfig) {
    ControlObject::set(ConfigKey(group, "track_drag_hover"), 0.0);
    if (allowLoadToPlayer(group, pConfig)) {
        if (allowDeckCloneAttempt(*pEvent, group)) {
            pEvent->accept();
            target.emitCloneDeck(pEvent->mimeData()->text(), group);
            return;
        } else {
            const QList<mixxx::FileInfo> files = dropEventFiles(
                    *pEvent->mimeData(), group, true, false);
            if (!files.isEmpty()) {
                pEvent->accept();
                target.emitTrackDropped(files.at(0).location(), group);
                return;
            }
        }
    }
    pEvent->ignore();
}
