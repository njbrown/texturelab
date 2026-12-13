#include "problemswidget.h"

#include "thememanager.h"
#include "tokens.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QSettings>
#include <QStyle>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

ProblemsWidget::ProblemsWidget(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    header = new QWidget(this);
    header->setObjectName("ProblemsHeader");
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(4, 2, 6, 2);
    hl->setSpacing(6);
    toggle = new QToolButton(header);
    toggle->setObjectName("ProblemsToggle");
    toggle->setCheckable(true);
    toggle->setAutoRaise(true);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setText("Problems");
    toggle->setToolTip("Show or hide the problems");
    hl->addWidget(toggle);
    summary = new QLabel(header);
    summary->setObjectName("ProblemsSummary");
    hl->addWidget(summary, 1);
    layout->addWidget(header);
    connect(toggle, &QToolButton::toggled, this, [this](bool open) {
        toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
        list->setVisible(open);
        QSettings().setValue("shaderEditor/problemsOpen", open);
        emit expandedChanged(open);
    });

    list = new QTreeWidget(this);
    list->setColumnCount(2);
    list->setHeaderHidden(true);
    list->setRootIsDecorated(false);
    list->setUniformRowHeights(true);
    list->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    list->header()->setStretchLastSection(true);
    layout->addWidget(list, 1);
    const bool open = QSettings().value("shaderEditor/problemsOpen", true).toBool();
    toggle->setChecked(open);
    toggle->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
    list->setVisible(open);
    connect(list, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
        const int index = list->indexOfTopLevelItem(item);
        if (index < 0 || index >= problems.size())
            return;
        const auto& p = problems[index];
        if (!p.library.isEmpty())
            emit libraryLineActivated(p.library, p.line);
        else if (p.line > 0)
            emit lineActivated(p.line);
        else if (!p.itemId.isEmpty())
            emit interfaceItemActivated(p.itemId);
    });
    connect(list, &QTreeWidget::itemClicked, list, &QTreeWidget::itemActivated);
    setProblems(QString(), {});
}

void ProblemsWidget::setProblems(const QString& shaderName, const QList<ShaderProblem>& all)
{
    problems = all;
    list->clear();
    const auto& theme = ThemeManager::instance().theme();
    int errors = 0, warnings = 0;
    for (const auto& p : problems) {
        const bool error = p.severity == ShaderProblem::Error;
        (error ? errors : warnings)++;
        QString where;
        if (!p.library.isEmpty() && p.line > 0)
            where = QStringLiteral("%1 %2.lib.glsl:%3")
                        .arg(error ? "✖" : "⚠", p.library)
                        .arg(p.line);
        else if (!p.library.isEmpty())
            where = QStringLiteral("%1 %2.lib.glsl").arg(error ? "✖" : "⚠", p.library);
        else if (p.line > 0)
            where = QStringLiteral("%1 %2").arg(error ? "✖" : "⚠").arg(p.line);
        else
            where = QStringLiteral("%1 %2").arg(error ? "✖" : "⚠")
                        .arg(p.source == ShaderProblem::Definition ? "Interface" : "Shader");
        auto* item = new QTreeWidgetItem(list, {where, p.message});
        item->setForeground(0, theme.color(error ? Tokens::DiagError : Tokens::DiagWarning));
        item->setToolTip(1, p.message);
    }
    if (shaderName.isEmpty())
        summary->setText(QString());
    else if (problems.isEmpty())
        summary->setText("None: compiles everywhere (WebGL2 and desktop)");
    else
        summary->setText(QStringLiteral("%1 error%2, %3 warning%4")
                             .arg(errors)
                             .arg(errors == 1 ? "" : "s")
                             .arg(warnings)
                             .arg(warnings == 1 ? "" : "s"));
    // The counts in the diagnostic colours, so a folded section still says
    // something is wrong.
    summary->setProperty("severity", errors ? "error" : warnings ? "warning" : "");
    summary->style()->unpolish(summary);
    summary->style()->polish(summary);
}

bool ProblemsWidget::isExpanded() const { return toggle->isChecked(); }

void ProblemsWidget::setExpanded(bool expanded) { toggle->setChecked(expanded); }

int ProblemsWidget::headerHeight() const
{
    return header->sizeHint().height();
}
