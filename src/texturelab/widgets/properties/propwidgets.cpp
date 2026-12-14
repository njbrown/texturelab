#include "propwidgets.h"
#include "../../models.h"
#include "../../props.h"
#include "colorpicker.h"
#include "gradientpicker.h"
#include "thememanager.h"

#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>
#include <climits>
#include <limits>

const int SLIDER_MAX = 1000;

class NoWheelSlider : public QSlider {
public:
    using QSlider::QSlider;
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

class NoWheelComboBox : public QComboBox {
public:
    using QComboBox::QComboBox;
    void wheelEvent(QWheelEvent* event) override { event->ignore(); }
};

// FLOAT PROP WIDGET
// https://stackoverflow.com/a/19007951
FloatPropWidget::FloatPropWidget()
{
    prop = nullptr;
    updating = false;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    slider = new NoWheelSlider(Qt::Horizontal, this);
    slider->setMinimum(0);
    slider->setMaximum(SLIDER_MAX);
    slider->setSingleStep(1);

    spinbox = new QDoubleSpinBox(this);
    spinbox->setMaximum(std::numeric_limits<double>::max());
    spinbox->setFixedWidth(60);

    auto hbox = new QHBoxLayout();
    hbox->addWidget(slider);
    hbox->addWidget(spinbox);

    vlayout->addLayout(hbox);

    this->setFixedHeight(80);

    connect(slider, &QSlider::valueChanged, [=](int val) {
        if (updating || !prop)
            return;
        updating = true;
        auto range = prop->maxValue - prop->minValue;
        auto finalValue = prop->minValue + range * (val / (double)SLIDER_MAX);
        spinbox->setValue(finalValue);
        updating = false;
        emit valueChanged(finalValue);
    });

    connect(spinbox, &QDoubleSpinBox::valueChanged, [=](double val) {
        if (updating || !prop)
            return;
        updating = true;
        auto range = prop->maxValue - prop->minValue;
        int sliderVal =
            (range > 0)
                ? qBound(0, (int)((val - prop->minValue) / range * SLIDER_MAX),
                         SLIDER_MAX)
                : 0;
        slider->setValue(sliderVal);
        updating = false;
        emit valueChanged(val);
    });
}

void FloatPropWidget::setProp(FloatProp* prop)
{
    this->prop = prop;
    updating = true;

    label->setText(prop->displayName);

    spinbox->setMinimum(prop->minValue);
    spinbox->setMaximum(std::numeric_limits<double>::max());
    spinbox->setSingleStep(prop->step);
    spinbox->setValue(prop->value);

    auto range = prop->maxValue - prop->minValue;
    int sliderVal =
        (range > 0)
            ? qBound(0,
                     (int)((prop->value - prop->minValue) / range * SLIDER_MAX),
                     SLIDER_MAX)
            : 0;
    slider->setValue(sliderVal);

    updating = false;
}

// INT PROP WIDGET
// https://stackoverflow.com/a/19007951
IntPropWidget::IntPropWidget()
{
    prop = nullptr;
    updating = false;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    slider = new NoWheelSlider(Qt::Horizontal, this);
    slider->setMinimum(0);
    slider->setMaximum(SLIDER_MAX);
    slider->setSingleStep(1);

    spinbox = new QSpinBox(this);
    spinbox->setMaximum(INT_MAX);
    spinbox->setFixedWidth(60);

    auto hbox = new QHBoxLayout();
    hbox->addWidget(slider);
    hbox->addWidget(spinbox);

    vlayout->addLayout(hbox);

    this->setFixedHeight(80);

    connect(slider, &QSlider::valueChanged, [=](int val) {
        if (updating || !prop)
            return;
        updating = true;
        auto range = prop->maxValue - prop->minValue;
        long finalValue =
            prop->minValue + (long)qRound(range * (val / (double)SLIDER_MAX));
        spinbox->setValue((int)finalValue);
        updating = false;
        emit valueChanged(finalValue);
    });

    connect(spinbox, &QSpinBox::valueChanged, [=](int val) {
        if (updating || !prop)
            return;
        updating = true;
        auto range = prop->maxValue - prop->minValue;
        int sliderVal = (range > 0) ? qBound(0,
                                             (int)((val - prop->minValue) /
                                                   (double)range * SLIDER_MAX),
                                             SLIDER_MAX)
                                    : 0;
        slider->setValue(sliderVal);
        updating = false;
        emit valueChanged((long)val);
    });
}

void IntPropWidget::setProp(IntProp* prop)
{
    this->prop = prop;
    updating = true;

    label->setText(prop->displayName);

    spinbox->setMinimum((int)prop->minValue);
    spinbox->setMaximum(INT_MAX);
    spinbox->setSingleStep((int)prop->step);
    spinbox->setValue((int)prop->value);

    auto range = prop->maxValue - prop->minValue;
    int sliderVal = (range > 0) ? qBound(0,
                                         (int)((prop->value - prop->minValue) /
                                               (double)range * SLIDER_MAX),
                                         SLIDER_MAX)
                                : 0;
    slider->setValue(sliderVal);

    updating = false;
}

// ENUM PROP WIDGET
// https://stackoverflow.com/a/19007951
EnumPropWidget::EnumPropWidget()
{
    prop = nullptr;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    // label
    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    // slider
    comboBox = new NoWheelComboBox(this);
    vlayout->addWidget(comboBox);

    this->setFixedHeight(80);

    connect(comboBox, &QComboBox::currentIndexChanged, [=](int item) {
        if (item >= 0)
            emit valueChanged(comboBox->itemData(item).toInt());
    });
}

void EnumPropWidget::setProp(EnumProp* prop)
{
    label->setText(prop->displayName);

    // Items carry the enum index they stand for, so a subset maps back.
    QList<int> indices = prop->offered;
    if (indices.isEmpty())
        for (int i = 0; i < prop->values.size(); ++i)
            indices.append(i);
    for (int i : indices)
        if (i >= 0 && i < prop->values.size())
            comboBox->addItem(prop->values[i], i);
    if (!indices.contains(prop->index))
        comboBox->addItem(prop->index >= 0 && prop->index < prop->values.size()
                              ? prop->values[prop->index]
                              : QString::number(prop->index),
                          prop->index); // shown as it is, not silently changed
    comboBox->setCurrentIndex(comboBox->findData(prop->index));

    this->prop = prop;
}

// STRING PROP WIDGET
StringPropWidget::StringPropWidget()
{
    prop = nullptr;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    lineEdit = new QLineEdit(this);
    vlayout->addWidget(lineEdit);

    textEdit = new QPlainTextEdit(this);
    textEdit->hide();
    vlayout->addWidget(textEdit);

    this->setFixedHeight(80);

    connect(lineEdit, &QLineEdit::textChanged,
            [=](const QString& text) { emit valueChanged(text); });

    connect(textEdit, &QPlainTextEdit::textChanged,
            [=]() { emit valueChanged(textEdit->toPlainText()); });
}

void StringPropWidget::setProp(StringProp* prop)
{
    label->setText(prop->displayName);
    lineEdit->setText(prop->value);
    textEdit->setPlainText(prop->value);

    this->prop = prop;
}

void StringPropWidget::setMultiline(bool multiline)
{
    if (multiline) {
        lineEdit->hide();
        textEdit->show();
        setFixedHeight(120);
    }
    else {
        textEdit->hide();
        lineEdit->show();
        setFixedHeight(80);
    }
}

// BOOL PROP WIDGET
// https://stackoverflow.com/a/19007951
BoolPropWidget::BoolPropWidget()
{
    prop = nullptr;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    // label
    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    // slider
    button = new QPushButton(this);
    vlayout->addWidget(button);

    this->setFixedHeight(80);

    connect(button, &QPushButton::pressed, [=]() {
        setValue(!this->value);
        emit valueChanged(this->value);
    });
}

void BoolPropWidget::setProp(BoolProp* prop)
{
    label->setText(prop->displayName);

    setValue(prop->value);
}

void BoolPropWidget::setValue(bool value)
{
    this->value = value;
    if (value) {
        button->setText("True");
    }
    else {
        button->setText("False");
    }
}

namespace {
// Color swatch that shows a checkerboard behind translucent colors. Shaped
// like the app's spinboxes (radius.sm corners, border.input outline).
class ColorSwatch : public QWidget {
public:
    QColor color;

    explicit ColorSwatch(QWidget* parent = nullptr) : QWidget(parent) {}

protected:
    void paintEvent(QPaintEvent*) override
    {
        const Theme& t = ThemeManager::instance().theme();
        const qreal radius = t.radius("sm");

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath path;
        path.addRoundedRect(r, radius, radius);

        painter.save();
        painter.setClipPath(path);
        if (color.alpha() < 255)
            drawCheckerboard(painter, rect());
        painter.fillRect(rect(), color);
        painter.restore();

        painter.setPen(QPen(t.color("border.input"), 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(path);
    }
};

// Height of a themed spinbox, so the swatch lines up with float/int props
int spinboxHeight()
{
    QDoubleSpinBox probe;
    probe.ensurePolished();
    return probe.sizeHint().height();
}
} // namespace

ColorPropWidget::ColorPropWidget()
{
    prop = nullptr;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    // label
    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    // color preview
    colorPreview = new ColorSwatch(this);
    colorPreview->setFixedHeight(spinboxHeight());
    colorPreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    colorPreview->setCursor(Qt::PointingHandCursor);
    colorPreview->installEventFilter(this);
    vlayout->addWidget(colorPreview);

    this->setFixedHeight(80);
}

void ColorPropWidget::setProp(ColorProp* prop)
{
    label->setText(prop->displayName);
    this->prop = prop;
    updateColorPreview();
}

void ColorPropWidget::updateColorPreview()
{
    if (prop) {
        static_cast<ColorSwatch*>(colorPreview)->color = prop->value;
        colorPreview->update();
    }
}

bool ColorPropWidget::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == colorPreview && event->type() == QEvent::MouseButtonPress) {
        auto picker = new ColorPicker();
        const QColor initialColor = prop->value;
        picker->setColor(initialColor);

        // Position dialog below the colorPreview widget
        QPoint globalPos = colorPreview->mapToGlobal(QPoint(0, 0));
        picker->move(globalPos.x(), globalPos.y() + colorPreview->height());

        connect(picker, &ColorPicker::onColorChanged, this,
                [this](const QColor& color) {
                    if (prop) {
                        prop->value = color;
                        updateColorPreview();
                        emit valuePreviewed(color);
                    }
                });
        // Closing commits (Escape has already reverted to initialColor via
        // onColorChanged, so a cancelled pick commits nothing).
        connect(picker, &ColorPicker::onClosed, this, [this, initialColor]() {
            if (prop && QColor(prop->value) != initialColor)
                emit valueChanged(prop->value);
        });
        connect(picker, &ColorPicker::onClosed, picker,
                &ColorPicker::deleteLater);

        picker->show();

        return true;
    }
    return QWidget::eventFilter(obj, event);
}

// GRADIENT PROP WIDGET
GradientPropWidget::GradientPropWidget()
{
    prop = nullptr;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    // label
    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    // gradient preview
    gradientPreview = new QWidget(this);
    gradientPreview->setFixedHeight(20);
    gradientPreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    gradientPreview->setCursor(Qt::PointingHandCursor);
    gradientPreview->installEventFilter(this);
    vlayout->addWidget(gradientPreview);

    this->setFixedHeight(80);
}

void GradientPropWidget::setProp(GradientProp* prop)
{
    label->setText(prop->displayName);
    this->prop = prop;
    updateGradientPreview();
}

void GradientPropWidget::updateGradientPreview()
{
    if (prop) {
        // Create a gradient preview using QLinearGradient
        QLinearGradient gradient(0, 0, 1, 0);
        gradient.setCoordinateMode(QGradient::StretchToDeviceMode);
        for (const auto& point : prop->value.points) {
            gradient.setColorAt(point.position, point.color);
        }

        QPalette palette;
        QPixmap pixmap(gradientPreview->width(), gradientPreview->height());
        QPainter painter(&pixmap);
        painter.fillRect(pixmap.rect(), gradient);
        painter.end();

        QString styleSheet = QString("border: 1px solid #888;");
        gradientPreview->setStyleSheet(styleSheet); // theme-exempt: dynamic gradient-data swatch

        // Set as background using palette
        palette.setBrush(gradientPreview->backgroundRole(), QBrush(pixmap));
        gradientPreview->setAutoFillBackground(true);
        gradientPreview->setPalette(palette);
    }
}

static bool sameGradient(const Gradient& a, const Gradient& b)
{
    if (a.points.size() != b.points.size())
        return false;
    for (int i = 0; i < a.points.size(); ++i) {
        if (a.points[i].position != b.points[i].position ||
            a.points[i].color != b.points[i].color)
            return false;
    }
    return true;
}

bool GradientPropWidget::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == gradientPreview && event->type() == QEvent::MouseButtonPress) {
        auto picker = new GradientPickerDialog();
        Gradient initialGradient = prop->value;
        picker->setGradient(initialGradient);

        // Position dialog below the gradientPreview widget
        QPoint globalPos = gradientPreview->mapToGlobal(QPoint(0, 0));
        picker->move(globalPos.x(), globalPos.y() + gradientPreview->height());

        connect(picker, &GradientPickerDialog::onGradientChanged, this,
                [this](const Gradient& gradient) {
                    if (prop) {
                        prop->value = gradient;
                        updateGradientPreview();
                        emit valuePreviewed(gradient);
                    }
                });

        connect(picker, &GradientPickerDialog::onGradientAccepted, this,
                [this, initialGradient](const Gradient& gradient) {
                    if (prop) {
                        prop->value = gradient;
                        updateGradientPreview();
                        if (!sameGradient(gradient, initialGradient))
                            emit valueChanged(gradient);
                    }
                });

        // Cancel only reverts the preview; nothing to record.
        connect(picker, &QDialog::rejected, this, [this, initialGradient]() {
            if (prop) {
                prop->value = initialGradient;
                updateGradientPreview();
                emit valuePreviewed(initialGradient);
            }
        });

        picker->exec();
        delete picker;

        return true;
    }
    return QWidget::eventFilter(obj, event);
}

void GradientPropWidget::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateGradientPreview();
}

ImagePropWidget::ImagePropWidget()
{
    prop = nullptr;

    auto vlayout = new QVBoxLayout(this);
    this->setLayout(vlayout);

    // label
    label = new QLabel(this);
    label->setText("");
    vlayout->addWidget(label);

    // image preview
    imagePreview = new QLabel(this);
    imagePreview->setFixedHeight(100);
    imagePreview->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    imagePreview->setAlignment(Qt::AlignCenter);
    imagePreview->setCursor(Qt::PointingHandCursor);
    imagePreview->setObjectName("ImagePreview"); // styled in app.qss.in
    imagePreview->setText("Click to select image");
    imagePreview->setScaledContents(false);
    imagePreview->installEventFilter(this);
    vlayout->addWidget(imagePreview);

    // clear button
    clearButton = new QPushButton("Clear Image", this);
    vlayout->addWidget(clearButton);

    connect(clearButton, &QPushButton::clicked, [this]() {
        if (prop) {
            prop->setAsset(QString());
            filePath.clear();
            updateImagePreview();
            emit valueChanged(QString());
        }
    });

    this->setFixedHeight(180);
}

void ImagePropWidget::setProp(ImageProp* prop)
{
    label->setText(prop->displayName);
    this->prop = prop;
    updateImagePreview();
}

void ImagePropWidget::updateImagePreview()
{
    if (prop && !prop->value.isNull()) {
        QPixmap pixmap = QPixmap::fromImage(prop->value);
        imagePreview->setPixmap(pixmap.scaled(imagePreview->size(),
                                              Qt::KeepAspectRatio,
                                              Qt::SmoothTransformation));
    }
    else {
        imagePreview->setPixmap(QPixmap());
        imagePreview->setText("Click to select image");
    }
}

bool ImagePropWidget::eventFilter(QObject* obj, QEvent* event)
{
    if (obj == imagePreview && event->type() == QEvent::MouseButtonPress) {
        QString fileName = QFileDialog::getOpenFileName(
            this, "Select Image",
            filePath.isEmpty() ? QDir::homePath()
                               : QFileInfo(filePath).absolutePath(),
            "Image Files (*.png *.jpg *.jpeg *.bmp *.tiff *.tga *.webp);;All "
            "Files (*)");

        if (!fileName.isEmpty()) {
            filePath = fileName;
            // The file's bytes go into the project as they are (PNG, JPEG,
            // WebP), or converted to PNG once (spec §A3).
            QString error;
            const QString id =
                AssetStore::instance().addImageFile(fileName, &error);
            if (id.isEmpty()) {
                QMessageBox::warning(this, "Select Image",
                                     QString("This image can't be used: %1.\n\n%2")
                                         .arg(error, fileName));
            }
            else if (prop) {
                prop->setAsset(id);
                updateImagePreview();
                emit valueChanged(prop->ref());
            }
        }

        return true;
    }
    return QWidget::eventFilter(obj, event);
}