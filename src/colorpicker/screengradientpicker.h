#pragma once

#include "gradient.h"

#include <QImage>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QRect>
#include <QVector>
#include <QWidget>

class QWheelEvent;

// One screen as it looked when picking began.
struct ScreenShot {
    // Where the screen is on the desktop, in logical pixels.
    QRect geometry;
    // Its pixels: geometry's size times the screen's pixel ratio.
    QImage image;
};

// Picks a gradient off the screen. The screen is frozen where it is, the
// user drags a path across it, and the colours under the path, from its
// start to its end, become the gradient.
//
// How closely the gradient follows those colours is the picker's precision:
// set before picking, or turned with the mouse wheel while picking. The
// colours themselves are handed over, so that the gradient can be made again
// at another precision without picking again.
//
// The frozen picture is one window per screen, each showing a screenshot
// taken when picking began: that way the press lands on a window of ours on
// every platform, and what is sampled is exactly what is seen.
class ScreenGradientPicker : public QObject {
    Q_OBJECT
public:
    // `parent` owns the picker and its windows. Under a modal dialog they
    // must be the dialog's own, or they would get no input.
    explicit ScreenGradientPicker(QWidget* parent);
    ~ScreenGradientPicker() override;

    // Whether the screen can be read here at all (it can't under Wayland).
    static bool isSupported();

    // Freezes the screen and waits for the drag. False, and nothing shown,
    // if no screen could be read.
    bool start();
    // Ends picking with nothing picked.
    void cancel();
    bool isActive() const;

    // 0 (the start and end colours only) to 1 (every pixel, as far as the
    // stops go): see Gradient::traced.
    static constexpr qreal DefaultPrecision = 0.4;
    qreal precision() const { return _precision; }
    void setPrecision(qreal precision);

    // The colours under `path` (desktop coordinates, logical pixels), spaced
    // evenly along its length; at most `maxSamples` of them. A point off
    // every screen takes the nearest pixel that is on one.
    static QVector<QColor> colorsAlong(const QVector<ScreenShot>& screens,
                                       const QVector<QPointF>& path, int maxSamples = 2048);
    // The gradient those colours make. Empty when the path has no length.
    static Gradient gradientAlong(const QVector<ScreenShot>& screens,
                                  const QVector<QPointF>& path,
                                  qreal precision = DefaultPrecision);

signals:
    // The colours under the path that was dragged, from its start to its
    // end: Gradient::traced makes the gradient of them.
    void colorsPicked(const QVector<QColor>& colors);
    // The wheel was turned while picking, or setPrecision gave a new value.
    void precisionChanged(qreal precision);
    // Picking is over, picked or not.
    void finished();

private:
    friend class ScreenPickOverlay;
    void finish(bool pick);
    void refresh();
    void turnWheel(QWheelEvent* event);

    QPointer<QWidget> owner;
    QVector<ScreenShot> screens;
    QVector<QPointer<QWidget>> overlays;
    QVector<QPointF> path;
    QPointF cursor;
    bool dragging = false;
    bool active = false;
    qreal _precision = DefaultPrecision;
    // Wheel turning not yet a whole step (a touchpad sends it in crumbs).
    int wheelTurned = 0;
};
