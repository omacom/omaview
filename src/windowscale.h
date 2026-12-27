#pragma once

#include <QEvent>
#include <QWindow>

// Wayland can scale a window differently from its screen. Qt only exposes
// the window's ratio directly to QML from 6.11.
class WindowScale : public QObject {
public:
    explicit WindowScale(QWindow *window) : QObject(window) {
        window->installEventFilter(this);
        window->setProperty("windowScale", window->devicePixelRatio());
    }

protected:
    bool eventFilter(QObject *object, QEvent *event) override {
        if (event->type() == QEvent::DevicePixelRatioChange)
            object->setProperty("windowScale", static_cast<QWindow *>(object)->devicePixelRatio());
        return false;
    }
};
