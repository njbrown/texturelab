#include "exportdialog.h"
#include "../models.h"
#include "../document.h"

#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

ExportDialog::ExportDialog(QWidget* parent) : QDialog(parent)
{
    setWindowTitle("Export Settings");
    setModal(true);
    setMinimumWidth(500);

    setupUI();
}

ExportDialog::~ExportDialog() {}

void ExportDialog::setDocument(TextureDocumentPtr document)
{
    this->project = document;
    if (project) {
        if (patternEdit) {
            patternEdit->setText(project->exportFilePattern);
        }
        exportDestination = project->exportDestination;
        updateDestinationDisplay();
    }
}

QString ExportDialog::getExportPattern() const
{
    return project ? project->exportFilePattern : "${project}_${name}";
}

void ExportDialog::setupUI()
{
    auto mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(15);

    // Destination section
    auto destLabel = new QLabel("<b>Destination:</b>");
    mainLayout->addWidget(destLabel);

    auto destLayout = new QHBoxLayout();
    destinationLabel = new QLabel("No destination selected");
    destinationLabel->setObjectName("ExportDestination"); // styled in app.qss.in
    destinationLabel->setWordWrap(true);
    destLayout->addWidget(destinationLabel, 1);

    chooseDestinationBtn = new QPushButton("Choose Folder");
    connect(chooseDestinationBtn, &QPushButton::clicked, this,
            &ExportDialog::onChooseDestination);
    destLayout->addWidget(chooseDestinationBtn);

    mainLayout->addLayout(destLayout);

    // Pattern section
    auto patternLabel = new QLabel("<b>Pattern:</b>");
    mainLayout->addWidget(patternLabel);

    auto patternLayout = new QHBoxLayout();
    patternEdit = new QLineEdit("${project}_${name}");
    patternLayout->addWidget(patternEdit, 1);

    resetPatternBtn = new QPushButton("Reset");
    connect(resetPatternBtn, &QPushButton::clicked, this,
            &ExportDialog::onResetPattern);
    patternLayout->addWidget(resetPatternBtn);

    mainLayout->addLayout(patternLayout);

    // Help text
    auto helpLabel = new QLabel(
        "<small><i>${project} - Project Name<br>${texture} - Texture Name<br>"
        "${name} - Output Node Name</i></small>");
    helpLabel->setObjectName("ExportHelp"); // styled in app.qss.in
    mainLayout->addWidget(helpLabel);

    // Spacer
    mainLayout->addStretch();

    // Buttons
    auto buttonLayout = new QHBoxLayout();
    buttonLayout->addStretch();

    cancelBtn = new QPushButton("Cancel");
    connect(cancelBtn, &QPushButton::clicked, this, &QDialog::reject);
    buttonLayout->addWidget(cancelBtn);

    okBtn = new QPushButton("OK");
    okBtn->setDefault(true);
    connect(okBtn, &QPushButton::clicked, this, &ExportDialog::onOk);
    buttonLayout->addWidget(okBtn);

    mainLayout->addLayout(buttonLayout);
}

void ExportDialog::updateDestinationDisplay()
{
    const bool empty = exportDestination.isEmpty();
    destinationLabel->setText(empty ? "No destination selected" : exportDestination);
    // "empty" drives the muted color via app.qss.in (#ExportDestination[empty="true"])
    destinationLabel->setProperty("empty", empty);
    destinationLabel->style()->unpolish(destinationLabel);
    destinationLabel->style()->polish(destinationLabel);
    chooseDestinationBtn->setText(empty ? "Choose Folder" : "...");
}

void ExportDialog::onChooseDestination()
{
    QString dir = QFileDialog::getExistingDirectory(
        this, "Select Export Destination", exportDestination,
        QFileDialog::ShowDirsOnly | QFileDialog::DontResolveSymlinks);

    // Only the dialog's copy changes here; onOk() commits it to the project,
    // so Cancel leaves the project untouched (setProject() resets the dialog
    // from the project the next time it's shown).
    if (!dir.isEmpty()) {
        exportDestination = dir;
        updateDestinationDisplay();
    }
}

void ExportDialog::onResetPattern()
{
    QString defaultPattern = "${project}_${name}";
    patternEdit->setText(defaultPattern);
}

void ExportDialog::onOk()
{
    // Get current pattern from the input
    QString pattern = patternEdit->text().trimmed();

    // Validate pattern
    if (pattern.isEmpty()) {
        QMessageBox::warning(this, "Invalid Pattern",
                             "Please specify an export pattern.");
        return;
    }

    // Commit to the project
    if (project && (project->exportFilePattern != pattern ||
                    project->exportDestination != exportDestination)) {
        project->exportFilePattern = pattern;
        project->exportDestination = exportDestination;
        emit settingsChanged();
    }

    // Close dialog
    accept();
}
