#include "toast.h"

#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QPropertyAnimation>
#include <QTimer>

void showToast(QWidget* parent, const QString& message, int durationMs)
{
    auto* toast = new QLabel(message, parent);
    toast->setObjectName("ViewToast");
    toast->setAlignment(Qt::AlignCenter);
    toast->adjustSize();
    toast->move((parent->width() - toast->width()) / 2,
                parent->height() - toast->height() - 50);

    auto fade = [toast](qreal from, qreal to) {
        auto* effect = new QGraphicsOpacityEffect(toast);
        toast->setGraphicsEffect(effect);
        auto* animation = new QPropertyAnimation(effect, "opacity");
        animation->setDuration(200);
        animation->setStartValue(from);
        animation->setEndValue(to);
        animation->start(QAbstractAnimation::DeleteWhenStopped);
    };
    fade(0.0, 1.0);
    toast->show();
    toast->raise();

    QTimer::singleShot(durationMs, toast, [toast, fade]() {
        fade(1.0, 0.0);
        QTimer::singleShot(200, toast, &QLabel::deleteLater);
    });
}
