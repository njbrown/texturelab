#pragma once

class QString;
class QWidget;

// A short message that fades in at the bottom centre of `parent` and fades
// out after `durationMs` (styled as #ViewToast in app.qss.in).
void showToast(QWidget* parent, const QString& message, int durationMs = 2000);
