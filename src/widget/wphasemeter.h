#pragma once
#include <QString>
#include <array>

#include "widget/wwidget.h"

class PlayerManager;
class VSyncThread;
class SkinContext;
class QDomNode;

// A display-only beat-phase meter and Rekordbox 7 bar-countdown bar at the next presentation time.
class WPhaseMeter : public WWidget {
    Q_OBJECT
  public:
    WPhaseMeter(PlayerManager* players, QWidget* parent);
    void setup(const QDomNode& node, const SkinContext& context);
    void slotRenderVSync(VSyncThread* thread);

  protected:
    void paintEvent(QPaintEvent* event) override;

  private:
    PlayerManager* m_players;
    bool m_vertical = false;
    int m_leftInset = 0;
    std::array<double, 2> m_phase{{-1.0, -1.0}};
    std::array<QString, 2> m_barCountdown;
};
