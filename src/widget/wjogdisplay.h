#pragma once

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QSharedPointer>
#include <QString>
#include <QTimer>
#include <cstdint>

#include "widget/wwidget.h"

class CDJJogController;
class VSyncThread;
class VisualPlayPosition;

class ControlProxy;
class QDomNode;
class QEvent;
class QHideEvent;
class QPaintEvent;
class QResizeEvent;
class QShowEvent;
class SkinContext;

// A rekordbox/CDJ style jog display for a single deck:
// an outer progress ring, a platter marker, a cue marker, an optional slip
// ring and the BPM/tempo/range in the centre. Everything is painted in code.
class WJogDisplay : public WWidget {
    Q_OBJECT
    Q_PROPERTY(bool seratoStyle MEMBER m_seratoStyle)
    Q_PROPERTY(QColor bezelColor MEMBER m_bezelColor)
    Q_PROPERTY(QColor ringColor READ ringColor WRITE setRingColor NOTIFY ringColorChanged)
    Q_PROPERTY(QColor ringTrackColor READ ringTrackColor WRITE setRingTrackColor NOTIFY ringTrackColorChanged)
    Q_PROPERTY(QColor markerColor READ markerColor WRITE setMarkerColor NOTIFY markerColorChanged)
    Q_PROPERTY(QColor cueMarkerColor READ cueMarkerColor WRITE setCueMarkerColor NOTIFY cueMarkerColorChanged)
    Q_PROPERTY(QColor slipColor READ slipColor WRITE setSlipColor NOTIFY slipColorChanged)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY textColorChanged)
    Q_PROPERTY(QColor subTextColor READ subTextColor WRITE setSubTextColor NOTIFY subTextColorChanged)
    Q_PROPERTY(QColor discColor READ discColor WRITE setDiscColor NOTIFY discColorChanged)
    Q_PROPERTY(int ringWidth READ ringWidth WRITE setRingWidth NOTIFY ringWidthChanged)
    Q_PROPERTY(bool useTrackColor READ useTrackColor WRITE setUseTrackColor NOTIFY useTrackColorChanged)
    // rekordbox "Switch JOG Display": true = HOT CUE COUNTDOWN (rekordbox default),
    // false = CURRENT CUE / SLIP (static red marker at the cue point).
    Q_PROPERTY(bool hotCueCountdown MEMBER m_hotCueCountdown)
    // rekordbox's on-screen jog shows only BPM and pitch; times live in the header.
    Q_PROPERTY(bool showTimes MEMBER m_showTimes)
    // Platter speed for the notch: 33.333 (default) or 45 rpm, like rekordbox's
    // "JOG rotation speed" preference.
    Q_PROPERTY(double platterRpm MEMBER m_platterRpm)

  public:
    explicit WJogDisplay(const QString& group, QWidget* parent = nullptr);

    ~WJogDisplay() override;

    void setup(const QDomNode& node, const SkinContext& context);

    QColor ringColor() const {
        return m_ringColor;
    }
    QColor ringTrackColor() const {
        return m_ringTrackColor;
    }
    QColor markerColor() const {
        return m_markerColor;
    }
    QColor cueMarkerColor() const {
        return m_cueMarkerColor;
    }
    QColor slipColor() const {
        return m_slipColor;
    }
    QColor textColor() const {
        return m_textColor;
    }
    QColor subTextColor() const {
        return m_subTextColor;
    }
    QColor discColor() const {
        return m_discColor;
    }
    int ringWidth() const {
        return m_ringWidth;
    }
    bool useTrackColor() const {
        return m_useTrackColor;
    }

  public slots:
    void setRingColor(const QColor& color);
    void setRingTrackColor(const QColor& color);
    void setMarkerColor(const QColor& color);
    void setCueMarkerColor(const QColor& color);
    void setSlipColor(const QColor& color);
    void setTextColor(const QColor& color);
    void setSubTextColor(const QColor& color);
    void setDiscColor(const QColor& color);
    void setRingWidth(int width);
    void setUseTrackColor(bool useTrackColor);

  signals:
    void ringColorChanged();
    void ringTrackColorChanged();
    void markerColorChanged();
    void cueMarkerColorChanged();
    void slipColorChanged();
    void textColorChanged();
    void subTextColorChanged();
    void discColorChanged();
    void ringWidthChanged();
    void useTrackColorChanged();

  protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void paintEvent(QPaintEvent* pEvent) override;
    void resizeEvent(QResizeEvent* pEvent) override;
    void changeEvent(QEvent* pEvent) override;
    void showEvent(QShowEvent* pEvent) override;
    void hideEvent(QHideEvent* pEvent) override;

  public slots:
    // Called on every display vsync (same signal WSpinny uses) for smooth motion.
    void slotRenderVSync(VSyncThread* pVSyncThread);

  private slots:
    void slotRenderTimerTimeout();

  private:
    void updateFonts();
    void updateRenderTimer();
    void refreshBpmText();
    void refreshTempoText();
    void refreshRangeText();
    QColor progressColor() const;

    CDJJogController* m_pCDJJog = nullptr;
    ControlProxy *m_pJogTouch, *m_pJogActive, *m_pCDJBypass, *m_pScratchEnable,
            *m_pScratchPosition, *m_pScratch2, *m_pScratch2Enable, *m_pJog;
    bool m_jogTouch = false, m_jogActive = false, m_scratching = false;
    bool m_playPositionDirty = true, m_ringWidthExplicit = false;
    bool m_mouseDown = false, m_mouseScratch = false, m_mouseUsedCDJ = false,
         m_mouseShift = false;
    QPointF m_lastMousePos;
    double m_mouseAngle = 0, m_lastMouseRadius = 0, m_mouseTickRemainder = 0,
           m_wheelTickRemainder = 0, m_slipPosition = 0;
    int64_t m_lastMoveUs = 0;
    QTimer m_scratch2IdleTimer;
    void releaseMouseScratch();
    const QString m_group;

    ControlProxy* m_pPlayPosition;
    ControlProxy* m_pDuration;
    ControlProxy* m_pCuePoint;
    ControlProxy* m_pHotcuePositions[8];
    ControlProxy* m_pTrackSampleRate;
    ControlProxy* m_pTrackLoaded;
    ControlProxy* m_pPlay;
    ControlProxy* m_pSlipEnabled;
    ControlProxy* m_pVisualBpm;
    ControlProxy* m_pRate;
    ControlProxy* m_pRateRange;
    ControlProxy* m_pRateDir;
    ControlProxy* m_pTrackColor;

    QTimer m_renderTimer;
    QSharedPointer<VisualPlayPosition> m_pVisualPlayPos;
    bool m_vsyncDriven = false;

    double m_playPosition;
    double m_duration;
    double m_cuePoint;
    bool m_seratoStyle = false;
    QColor m_bezelColor; // Invalid preserves existing skins.
    bool m_hotCueCountdown = true;
    bool m_showTimes = true;
    double m_platterRpm = 33.333;
    double m_trackSampleRate;
    bool m_trackLoaded;
    bool m_playing;
    bool m_slipEnabled;
    double m_visualBpm;
    double m_rate;
    double m_rateRange;
    double m_rateDir;
    double m_trackColor;

    QString m_bpmIntegerText;
    QString m_bpmDecimalText;
    QString m_tempoText;
    QString m_rangeText;

    QFont m_bpmIntegerFont;
    QFont m_bpmDecimalFont;
    QFont m_tempoFont;
    QFont m_rangeFont;

    QColor m_ringColor;
    QColor m_ringTrackColor;
    QColor m_markerColor;
    QColor m_cueMarkerColor;
    QColor m_slipColor;
    QColor m_textColor;
    QColor m_subTextColor;
    QColor m_discColor;
    int m_ringWidth;
    bool m_useTrackColor;
};
