#pragma once
// Opt-in native rendering probe. Never enabled in ordinary application use.
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QPainter>
#include <QMouseEvent>
#include "widget/wpushbutton.h"
#include <QOpenGLWindow>
#include "widget/wglwidget.h"
#include "control/controlobject.h"

inline void captureRbLayouts(QWidget* window, QWidget* skin) {
    const QString output = qEnvironmentVariable("MIXXX_RB_CAPTURE_DIR");
    if (output.isEmpty()) return;
    QDir().mkpath(output);
    auto step = std::make_shared<int>(0);
    auto timer = new QTimer(window);
    QObject::connect(timer, &QTimer::timeout, window, [=] {
        const int n = (*step)++;
        // 0 -> 1 -> 0 is exercised at each size; FX defaults follow mode.
        const int modes[] = {0,1,0,0,1,0,0,1};
        if (n >= 16) { timer->stop(); qApp->quit(); return; }
        const int index = n / 2;
        const int mode = modes[index];
        const int w = index < 3 ? 1440 : 1512;
        const int h = index < 3 ? 900 : 982;
        if (n == 0) {
            for (int d = 1; d <= 2; ++d)
                ControlObject::set(ConfigKey(QString("[Channel%1]").arg(d), "playposition"), 0.12);
            ControlObject::set(ConfigKey("[EffectRack1_EffectUnit1_Effect1]", "loaded_effect"), 1);
            const auto tabs = skin->findChildren<WPushButton*>("PadTab");
            int i = 0;
            for (auto tab : tabs) {
                const int target = i++ % 6;
                QMouseEvent press(QEvent::MouseButtonPress,QPointF(3,3),QPointF(3,3),
                        Qt::LeftButton,Qt::LeftButton,Qt::NoModifier);
                QCoreApplication::sendEvent(tab,&press);
                const int deck = i <= 6 ? 1 : 2;
                const auto key = ConfigKey("[Skin]",QString("rb_pad_mode%1").arg(deck));
                if (ControlObject::get(key) != target) qFatal("Pad tab failed enum selection");
            }
            ControlObject::set(ConfigKey("[Skin]", "rb_pad_mode1"),0);
            ControlObject::set(ConfigKey("[Skin]", "rb_pad_mode2"),0);
        }
        if (n % 2 == 0) {
            ControlObject::set(ConfigKey("[Skin]", "rb_ui_layout"), mode);
            ControlObject::set(ConfigKey("[Skin]", "rb_show_beatfx"), mode == 0);
            ControlObject::set(ConfigKey("[Skin]", "show_mixer"), index == 6);
            if (index >= 6) ControlObject::set(ConfigKey("[Skin]", "rb_show_beatfx"), index == 7);
            skin->setFixedSize(w,h);
            window->adjustSize();
            return;
        }
        const QString base = (index == 6 ? QString("mixer-fx-hidden") : index == 7 ? QString("vert-fx-expanded") : QString("%1-%2x%3").arg(mode ? "vert" : "horiz").arg(w).arg(h));
        // QWidget::grab omits native child windows. Composite their actual
        // framebuffers at their measured widget positions, without capturing
        // the user's desktop or changing window stacking.
        auto capture = skin->grab();
        QPainter painter(&capture);
        for (auto widget : skin->findChildren<QWidget*>()) {
            auto gl = dynamic_cast<WGLWidget*>(widget);
            if (!gl || !gl->isVisible() || !gl->getOpenGLWindow()) continue;
            const auto frame = gl->getOpenGLWindow()->grabFramebuffer();
            painter.drawImage(QRect(gl->mapTo(skin,QPoint()),gl->size()),frame);
        }
        painter.end();
        capture.save(output + "/" + base + ".png");
        QJsonArray widgets;
        for (auto widget : skin->findChildren<QWidget*>()) {
            if (!widget->isVisible() || widget->objectName().isEmpty()) continue;
            const auto point = widget->mapTo(skin,QPoint());
            widgets.append(QJsonObject{{"name",widget->objectName()}, {"x",point.x()},
                    {"y",point.y()}, {"width",widget->width()}, {"height",widget->height()}});
        }
        QFile file(output + "/" + base + ".json");
        file.open(QIODevice::WriteOnly);
        file.write(QJsonDocument(widgets).toJson());
    });
    // Allow genuine track analyses and overview images to finish before capture.
    QTimer::singleShot(15000, window, [=] { timer->start(2000); });
}
