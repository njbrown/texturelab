#pragma once

#include <QFrame>
#include <QImage>
#include <QMainWindow>
#include <functional>

class QToolBar;
class Viewer3D;
class View3DWidget : public QMainWindow {
    Q_OBJECT

public:
    View3DWidget();
    Viewer3D* viewer;

    void reRender();

    // What 📷 Copy and 💾 Save produce: the viewport at its size x
    // supersampling, with alpha when the background is transparent. Both
    // use this, so they give the same pixels.
    QImage captureImage() const;
    // The active scene's (spec §C5.4: "at its own size x supersampling").
    int captureSupersampling = 2;

    void copyToClipboard();
    void saveToFile();

    // The file name Save suggests, without extension. Set by the host.
    std::function<QString()> suggestedFileName;

signals:
    // ⤢ Present: open the Presentation layout.
    void presentRequested();

private:
    QToolBar* toolbar = nullptr;
};
