#pragma once

#include <QCache>
#include <QPersistentModelIndex>
#include <QPixmap>
#include <QPushButton>

#include "control/pollingcontrolproxy.h"
#include "library/tabledelegates/tableitemdelegate.h"
#include "track/track_decl.h"
#include "track/trackid.h"
#include "util/parented_ptr.h"

class ControlProxy;
class PreviewButtonDelegate;
class QMouseEvent;
class WLibraryTableView;

// Interactive inline mini-waveform preview widget used as the active hover/scrub
// editor within PreviewButtonDelegate.
class LibraryPreviewButton : public QPushButton {
    Q_OBJECT
  public:
    explicit LibraryPreviewButton(
            QWidget* parent,
            const PreviewButtonDelegate* pDelegate = nullptr,
            const QModelIndex& index = QModelIndex());

    void paint(QPainter* painter);

  signals:
    void scrubRequested(double fraction, bool isDrag);
    void togglePlayPauseRequested();

  protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

  private:
    double fractionForX(double x) const;

    const PreviewButtonDelegate* m_pDelegate;
    QPersistentModelIndex m_index;
    int m_hoverX;
    bool m_scrubbing;
    bool m_playButtonPressed;
};

class PreviewButtonDelegate : public TableItemDelegate {
    Q_OBJECT

  public:
    PreviewButtonDelegate(WLibraryTableView* parent, int column);
    ~PreviewButtonDelegate() override;

    QWidget* createEditor(
            QWidget* parent,
            const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;

    // Apparently this no-op override is required to trigger a paint
    // event after row has been painted with the 'selected' style. (Qt 5)
    void setEditorData(
            QWidget* editor,
            const QModelIndex& index) const override;
    // Seems this is not required
    void setModelData(
            QWidget* editor,
            QAbstractItemModel* model,
            const QModelIndex& index) const override;
    void paintItem(
            QPainter* painter,
            const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;
    QSize sizeHint(
            const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;
    void updateEditorGeometry(QWidget* editor,
            const QStyleOptionViewItem& option,
            const QModelIndex& index) const override;

    void paintMiniWaveform(
            QPainter* painter,
            const QRect& rect,
            const QModelIndex& index,
            bool isHovered,
            int hoverX) const;

    bool isTrackLoadedInPreviewDeckAndPlaying(
            const QModelIndex& index) const {
        if (!isPreviewDeckPlaying()) {
            // No need to query additional data from the table
            return false;
        }
        return isTrackLoadedInPreviewDeck(index);
    }

  signals:
    void loadTrackToPlayer(const TrackPointer& pTrack, const QString& group, bool play);
    void buttonSetChecked(bool);

  public slots:
    void cellEntered(const QModelIndex& index);
    void buttonClicked();
    void previewDeckPlayChanged(double v);

  private slots:
    void slotScrubRequested(double fraction, bool isDrag);
    void slotPreviewDeckTrackChanged(
            const QString& group,
            TrackPointer pNewTrack,
            TrackPointer pOldTrack);
    void slotGuiTick50ms(double);

  private:
    bool isPreviewDeckPlaying() const;
    bool isTrackLoadedInPreviewDeck(
            const QModelIndex& index) const;
    void repaintPreviewColumn() const;

    const int m_column;

    const parented_ptr<ControlProxy> m_pPreviewDeckPlay;
    const parented_ptr<ControlProxy> m_pPreviewDeckPlayPosition;
    const parented_ptr<ControlProxy> m_pGuiTick50ms;
    PollingControlProxy m_pCueGotoAndPlay;

    const parented_ptr<LibraryPreviewButton> m_pButton;

    QPersistentModelIndex m_currentEditedCellIndex;
    double m_pendingSeekFraction;
    TrackId m_pendingSeekTrackId;
    mutable QCache<QString, QPixmap> m_waveformPixmapCache;
};
