#include "screengradientpicker.h"

#include <QCursor>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QWidget>
#include <QWindow>
#include <cmath>

namespace {

qreal pathLength(const QVector<QPointF>& path)
{
    qreal length = 0;
    for (int i = 1; i < path.size(); ++i)
        length += QLineF(path[i - 1], path[i]).length();
    return length;
}

// A drag shorter than this is a click, not a path.
const qreal kMinimumDrag = 4.0;

QColor pixelAt(const QVector<ScreenShot>& screens, const QPointF& point)
{
    // The screen the point is on, or else the one it is nearest.
    const ScreenShot* best = nullptr;
    qreal bestDistance = 0;
    for (const auto& screen : screens) {
        if (screen.image.isNull() || screen.geometry.isEmpty())
            continue;
        const QRectF r(screen.geometry);
        const qreal dx = qMax(qMax(r.left() - point.x(), point.x() - r.right()), 0.0);
        const qreal dy = qMax(qMax(r.top() - point.y(), point.y() - r.bottom()), 0.0);
        const qreal distance = dx * dx + dy * dy;
        if (!best || distance < bestDistance) {
            best = &screen;
            bestDistance = distance;
        }
    }
    if (!best)
        return QColor(Qt::black);
    const QRectF r(best->geometry);
    const qreal sx = best->image.width() / r.width();
    const qreal sy = best->image.height() / r.height();
    const int x = qBound(0, int(std::floor((point.x() - r.left()) * sx)), best->image.width() - 1);
    const int y = qBound(0, int(std::floor((point.y() - r.top()) * sy)), best->image.height() - 1);
    return best->image.pixelColor(x, y);
}

// Averages each colour with its neighbours `radius` either side, so that
// noise and dither along a long path don't each take a stop.
QVector<QColor> smoothed(const QVector<QColor>& colors, int radius)
{
    if (radius <= 0)
        return colors;
    const int n = colors.size();
    QVector<QColor> out(n);
    for (int i = 0; i < n; ++i) {
        int r = 0, g = 0, b = 0, count = 0;
        for (int j = qMax(0, i - radius); j <= qMin(n - 1, i + radius); ++j) {
            r += colors[j].red();
            g += colors[j].green();
            b += colors[j].blue();
            ++count;
        }
        out[i] = QColor(r / count, g / count, b / count);
    }
    return out;
}

} // namespace

// One screen's frozen picture, with the path drawn on it.
class ScreenPickOverlay : public QWidget {
public:
    ScreenPickOverlay(ScreenGradientPicker* picker, int index, QWidget* parent)
        : QWidget(parent, Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
          picker(picker), index(index)
    {
        setWindowTitle(ScreenGradientPicker::tr("Pick Gradient"));
        setAttribute(Qt::WA_OpaquePaintEvent);
        setCursor(Qt::CrossCursor);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
    }

protected:
    const ScreenShot& shot() const { return picker->screens[index]; }
    // What is under a point of this window: the window shows its screen from
    // the screen's corner, wherever the window manager has put the window.
    QPointF onDesktop(const QPointF& local) const { return local + shot().geometry.topLeft(); }
    QPointF onWindow(const QPointF& desktop) const { return desktop - shot().geometry.topLeft(); }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.drawImage(QRectF(QPointF(0, 0), QSizeF(shot().geometry.size())), shot().image);
        painter.setRenderHint(QPainter::Antialiasing);

        // The path so far: light on dark, so it shows on anything.
        if (picker->path.size() > 1) {
            QPainterPath line;
            line.moveTo(onWindow(picker->path.first()));
            for (int i = 1; i < picker->path.size(); ++i)
                line.lineTo(onWindow(picker->path[i]));
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor(0, 0, 0, 200), 4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(line);
            painter.setPen(QPen(Qt::white, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPath(line);
            painter.setPen(QPen(QColor(0, 0, 0, 200), 1));
            painter.setBrush(Qt::white);
            painter.drawEllipse(onWindow(picker->path.first()), 3.5, 3.5);
        }

        // What it gives, beside the cursor.
        const QPointF cursor = onWindow(picker->cursor);
        if (picker->dragging && rect().contains(cursor.toPoint())) {
            const QVector<QColor> colors =
                ScreenGradientPicker::colorsAlong(picker->screens, picker->path, 180);
            if (colors.size() > 1) {
                QRectF strip(cursor.x() + 18, cursor.y() + 22, 180, 16);
                if (strip.right() > width() - 8)
                    strip.moveRight(cursor.x() - 18);
                if (strip.bottom() > height() - 8)
                    strip.moveBottom(cursor.y() - 22);
                painter.setPen(Qt::NoPen);
                painter.setBrush(QColor(0, 0, 0, 220));
                painter.drawRoundedRect(strip.adjusted(-3, -3, 3, 3), 3, 3);
                painter.setRenderHint(QPainter::Antialiasing, false);
                for (int i = 0; i < colors.size(); ++i) {
                    const qreal x0 = strip.left() + strip.width() * i / colors.size();
                    const qreal x1 = strip.left() + strip.width() * (i + 1) / colors.size();
                    painter.fillRect(QRectF(x0, strip.top(), x1 - x0 + 0.5, strip.height()),
                                     colors[i]);
                }
                painter.setRenderHint(QPainter::Antialiasing);
            }
        }

        // What to do, until the drag begins.
        if (!picker->dragging) {
            const QString hint = ScreenGradientPicker::tr(
                "Drag across the screen to sample a gradient.  Esc cancels.");
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() + 1);
            painter.setFont(f);
            const QRectF text = painter.fontMetrics().boundingRect(hint);
            QRectF box(0, 0, text.width() + 28, text.height() + 16);
            box.moveCenter(QPointF(width() / 2.0, 0));
            box.moveTop(24);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 215));
            painter.drawRoundedRect(box, 6, 6);
            painter.setPen(Qt::white);
            painter.drawText(box, Qt::AlignCenter, hint);
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) {
            picker->path = {onDesktop(event->position())};
            picker->cursor = picker->path.first();
            picker->dragging = true;
            picker->refresh();
        }
        else {
            picker->finish(false);
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        picker->cursor = onDesktop(event->position());
        if (picker->dragging) {
            // Skip repeats: they add nothing and the path is walked often.
            if (QLineF(picker->path.last(), picker->cursor).length() >= 1.0)
                picker->path.append(picker->cursor);
            picker->refresh();
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton || !picker->dragging)
            return;
        picker->path.append(onDesktop(event->position()));
        picker->finish(true);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape)
            picker->finish(false);
        // Nothing else reaches the dialog behind while picking.
        event->accept();
    }

    void closeEvent(QCloseEvent* event) override
    {
        // Closed from outside (Alt+F4, the window manager): that cancels.
        event->ignore();
        picker->finish(false);
    }

private:
    ScreenGradientPicker* picker;
    int index;
};

ScreenGradientPicker::ScreenGradientPicker(QWidget* parent) : QObject(parent), owner(parent) {}

ScreenGradientPicker::~ScreenGradientPicker()
{
    for (const auto& overlay : overlays)
        delete overlay.data();
}

bool ScreenGradientPicker::isSupported()
{
    // Wayland lets no client read the screen; Qt has no screenshot there.
    return !QGuiApplication::platformName().startsWith(QLatin1String("wayland"));
}

bool ScreenGradientPicker::isActive() const { return active; }

bool ScreenGradientPicker::start()
{
    if (active)
        return true;
    if (!isSupported())
        return false;

    screens.clear();
    QVector<QScreen*> shown;
    for (QScreen* screen : QGuiApplication::screens()) {
        const QPixmap grab = screen->grabWindow(0);
        if (grab.isNull())
            continue;
        screens.append({screen->geometry(), grab.toImage().convertToFormat(QImage::Format_RGB32)});
        shown.append(screen);
    }
    if (screens.isEmpty())
        return false;

    path.clear();
    dragging = false;
    active = true;
    cursor = QCursor::pos();

    QWidget* underCursor = nullptr;
    for (int i = 0; i < screens.size(); ++i) {
        auto* overlay = new ScreenPickOverlay(this, i, owner);
        overlays.append(overlay);
        overlay->setGeometry(screens[i].geometry);
#ifdef Q_OS_MACOS
        // Full screen there is a new Space, with an animation.
        overlay->show();
#else
        overlay->winId(); // a native window, to put on its screen
        if (overlay->windowHandle())
            overlay->windowHandle()->setScreen(shown[i]);
        overlay->showFullScreen();
#endif
        overlay->raise();
        if (!underCursor || screens[i].geometry.contains(cursor.toPoint()))
            underCursor = overlay;
    }
    // Escape has to reach us, whichever window the system thinks is active.
    underCursor->activateWindow();
    underCursor->setFocus();
    underCursor->grabKeyboard();
    return true;
}

void ScreenGradientPicker::cancel() { finish(false); }

void ScreenGradientPicker::refresh()
{
    for (const auto& overlay : overlays)
        if (overlay)
            overlay->update();
}

void ScreenGradientPicker::finish(bool pick)
{
    if (!active)
        return;
    active = false;
    dragging = false;

    Gradient gradient;
    if (pick)
        gradient = gradientAlong(screens, path);

    for (const auto& overlay : overlays) {
        if (!overlay)
            continue;
        if (QWidget::keyboardGrabber() == overlay)
            overlay->releaseKeyboard();
        overlay->hide();
        overlay->deleteLater();
    }
    overlays.clear();
    screens.clear();
    path.clear();
    if (owner) {
        owner->raise();
        owner->activateWindow();
    }

    if (!gradient.points.isEmpty())
        emit gradientPicked(gradient);
    emit finished();
}

QVector<QColor> ScreenGradientPicker::colorsAlong(const QVector<ScreenShot>& screens,
                                                  const QVector<QPointF>& path, int maxSamples)
{
    QVector<QColor> colors;
    if (path.isEmpty() || screens.isEmpty() || maxSamples < 1)
        return colors;
    const qreal length = pathLength(path);
    if (length <= 0) {
        colors.append(pixelAt(screens, path.first()));
        return colors;
    }

    // One for each pixel travelled, fewer on a path longer than that allows.
    const int count = qBound(2, int(std::ceil(length)) + 1, qMax(2, maxSamples));
    colors.reserve(count);
    int segment = 1;
    qreal before = 0; // length of the path up to path[segment - 1]
    for (int i = 0; i < count; ++i) {
        const qreal at = length * i / (count - 1);
        qreal step = QLineF(path[segment - 1], path[segment]).length();
        while (segment < path.size() - 1 && before + step < at) {
            before += step;
            ++segment;
            step = QLineF(path[segment - 1], path[segment]).length();
        }
        const qreal t = step > 0 ? qBound(0.0, (at - before) / step, 1.0) : 0.0;
        colors.append(pixelAt(screens, path[segment - 1] + (path[segment] - path[segment - 1]) * t));
    }
    return colors;
}

Gradient ScreenGradientPicker::gradientAlong(const QVector<ScreenShot>& screens,
                                             const QVector<QPointF>& path)
{
    if (pathLength(path) < kMinimumDrag)
        return Gradient();
    const QVector<QColor> colors = colorsAlong(screens, path);
    return Gradient::fromSamples(smoothed(colors, colors.size() / 300));
}
