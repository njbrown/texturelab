#ifndef EXPORTDIALOG_H
#define EXPORTDIALOG_H

#include <QDialog>
#include <QSharedPointer>
#include <QString>

class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

class TextureDocument;
typedef QSharedPointer<TextureDocument> TextureDocumentPtr;

class ExportDialog : public QDialog {
    Q_OBJECT

public:
    explicit ExportDialog(QWidget* parent = nullptr);
    ~ExportDialog();

    // Export settings are the file's (spec §A4 manifest "export").
    void setDocument(TextureDocumentPtr document);

    QString getExportDestination() const { return exportDestination; }
    QString getExportPattern() const;

signals:
    // OK changed the document's export folder or file pattern; the document
    // needs saving.
    void settingsChanged();

private slots:
    void onChooseDestination();
    void onResetPattern();
    void onOk();

private:
    void setupUI();
    void updateDestinationDisplay();

    TextureDocumentPtr project;
    QString exportDestination;

    // UI components
    QLabel* destinationLabel;
    QPushButton* chooseDestinationBtn;
    QLineEdit* patternEdit;
    QPushButton* resetPatternBtn;
    QPushButton* okBtn;
    QPushButton* cancelBtn;
};

#endif // EXPORTDIALOG_H
