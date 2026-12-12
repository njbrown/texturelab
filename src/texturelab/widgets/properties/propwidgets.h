#include "../../colorpicker/gradient.h"
#include <QVector>
#include <QWidget>

class QLabel;
class QSlider;
class QDoubleSpinBox;
class QSpinBox;
class QComboBox;
class QPushButton;
class QLineEdit;
class QPlainTextEdit;

struct FloatProp;
struct IntProp;
struct EnumProp;
struct BoolProp;
struct ColorProp;
struct ImageProp;
struct GradientProp;
class StringProp;
class Gradient;

// https://stackoverflow.com/a/19007951
class FloatPropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QSlider* slider;
    QDoubleSpinBox* spinbox;

    FloatProp* prop;
    bool updating;

public:
    FloatPropWidget();
    void setProp(FloatProp* prop);
signals:
    void valueChanged(float);
};

class IntPropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QSlider* slider;
    QSpinBox* spinbox;

    IntProp* prop;
    bool updating;

public:
    IntPropWidget();
    void setProp(IntProp* prop);
signals:
    void valueChanged(long);
};

class EnumPropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QComboBox* comboBox;

    EnumProp* prop;

public:
    EnumPropWidget();
    void setProp(EnumProp* prop);
signals:
    void valueChanged(int);
};

class StringPropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QLineEdit* lineEdit;
    QPlainTextEdit* textEdit;

    StringProp* prop;

public:
    StringPropWidget();
    void setProp(StringProp* prop);
    void setMultiline(bool multiline);
signals:
    void valueChanged(QString);
};

class BoolPropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QPushButton* button;

    BoolProp* prop;
    bool value;

    void setValue(bool value);

public:
    BoolPropWidget();
    void setProp(BoolProp* prop);
signals:
    void valueChanged(bool);
};

class ColorPropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QWidget* colorPreview;

    ColorProp* prop;

    void updateColorPreview();

public:
    ColorPropWidget();
    void setProp(ColorProp* prop);
    bool eventFilter(QObject* obj, QEvent* event) override;
signals:
    // Live updates while the picker is open (apply, but don't record undo).
    void valuePreviewed(QColor);
    // Once when the picker closes with a different color. Not emitted on
    // cancel, which reverts through valuePreviewed instead.
    void valueChanged(QColor);
};

class GradientPropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QWidget* gradientPreview;

    GradientProp* prop;

    void updateGradientPreview();

public:
    GradientPropWidget();
    void setProp(GradientProp* prop);
    bool eventFilter(QObject* obj, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
signals:
    // See ColorPropWidget: live while the picker is open, then one commit.
    void valuePreviewed(Gradient);
    void valueChanged(Gradient);
};

class ImagePropWidget : public QWidget {
    Q_OBJECT

    QLabel* label;
    QLabel* imagePreview;
    QPushButton* clearButton;

    ImageProp* prop;
    QString filePath;

    void updateImagePreview();

public:
    ImagePropWidget();
    void setProp(ImageProp* prop);
    bool eventFilter(QObject* obj, QEvent* event) override;
signals:
    // "asset:<id>" of the new image (already in the AssetStore), or "".
    void valueChanged(QString);
};
