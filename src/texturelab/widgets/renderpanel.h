#pragma once

// The Render panel (spec §C5.4): the final render of the active scene at
// its Render settings, up to 4096 on either side with 1/2/4x supersampling
// (drawn in tiles when the GPU can't hold it at once), transparent or not,
// as an 8 or 16-bit PNG or a JPG, then copied or saved. A progress bar
// follows the tiles and Esc cancels.

#include "document.h"

#include <QImage>
#include <QWidget>
#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QUndoStack;
class Viewer3D;

class RenderPanel : public QWidget {
    Q_OBJECT

public:
    RenderPanel(Viewer3D* viewer, QWidget* parent = nullptr);

    void setDocument(const TextureDocumentPtr& document, QUndoStack* documentStack);
    // Shows the active scene's settings.
    void refresh();

    // Renders at the settings; the image stays for Copy and Save.
    void render();
    void cancel();
    bool isRendering() const { return rendering; }
    void copyToClipboard();
    void saveToFile();
    // Stores the last render in the file as its scene's gallery cover.
    void useAsCover();
    const QImage& lastImage() const { return image; }

    // The file name Save suggests, without extension. Set by the host.
    std::function<QString()> suggestedFileName;

    static const QList<QPair<QString, QSize>>& presets();

protected:
    void keyPressEvent(QKeyEvent* event) override;

private:
    void edit(const QString& text, const std::function<void(PresentationScene&)>& change);
    bool jpg() const;

    Viewer3D* viewer;
    TextureDocumentPtr document;
    QUndoStack* stack = nullptr;
    bool updating = false;

    QComboBox* preset;
    QSpinBox* width;
    QSpinBox* height;
    QComboBox* supersampling;
    QComboBox* format;
    QCheckBox* transparent;
    QCheckBox* frameGuide;
    QLabel* notice;
    QPushButton* renderButton;
    QPushButton* copyButton;
    QPushButton* saveButton;
    QPushButton* coverButton;
    QLabel* coverNote;
    QProgressBar* progress;
    QLabel* preview;
    QLabel* info;

    bool rendering = false;
    bool cancelled = false;
    QImage image;
    QString imageSceneId; // the scene `image` is a render of
};
