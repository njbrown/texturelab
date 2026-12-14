#include "shadereditorwidget.h"

#include "codeeditor.h"
#include "findbar.h"
#include "glslhighlighter.h"
#include "problemswidget.h"
#include "shaderinterfacewidget.h"
#include "textureinstancenode.h"
#include "shadertexture.h"
#include "undo/documentcommands.h"
#include "widgets/themedicon.h"
#include "thememanager.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QTextBrowser>
#include <QFrame>
#include <QMessageBox>
#include <QMenu>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QEvent>
#include <QStyle>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QUndoStack>
#include <QVBoxLayout>

namespace {
constexpr int kDebounceMs = 400;

QToolButton* headerButton(const QString& icon, const QString& text, const QString& tip,
                          QWidget* parent)
{
    auto* b = new QToolButton(parent);
    if (!icon.isEmpty())
        b->setIcon(themedToolIcon(icon));
    b->setText(text);
    b->setToolTip(tip);
    b->setAutoRaise(true);
    b->setToolButtonStyle(icon.isEmpty() ? Qt::ToolButtonTextOnly
                                         : Qt::ToolButtonTextBesideIcon);
    return b;
}
} // namespace

ShaderEditorWidget::ShaderEditorWidget(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    // Header: ◀ Graph | name — context | [Add to Graph] [Auto] [▶ Compile]
    auto* header = new QWidget(this);
    header->setObjectName("ShaderEditorHeader");
    auto* hl = new QHBoxLayout(header);
    hl->setContentsMargins(4, 3, 4, 3);
    hl->setSpacing(4);
    backButton = headerButton(":/icons/arrow-left.svg", "Graph",
                              "Back to the Graph layout (Esc)", header);
    connect(backButton, &QToolButton::clicked, this, [this]() {
        commit();
        emit backToGraphRequested();
    });
    hl->addWidget(backButton);
    title = new QLabel(header);
    title->setObjectName("ShaderEditorTitle");
    QFont tf = title->font();
    tf.setBold(true);
    title->setFont(tf);
    hl->addWidget(title);
    contextLabel = new QLabel(header);
    contextLabel->setObjectName("ShaderEditorContext");
    contextLabel->setTextFormat(Qt::PlainText);
    hl->addWidget(contextLabel, 1);
    addButton = headerButton(":/icons/plus.svg", "Add to Graph",
                             "Add a node using this shader to the graph", header);
    connect(addButton, &QToolButton::clicked, this, [this]() {
        if (current)
            emit addToGraphRequested(current);
    });
    hl->addWidget(addButton);
    templatesButton = headerButton(QString(), "Templates", "Start over from a template", header);
    templatesButton->setPopupMode(QToolButton::InstantPopup);
    auto* templatesMenu = new QMenu(templatesButton);
    templatesMenu->setToolTipsVisible(true);
    for (const auto& t : shadersource::templates()) {
        const QString id = t.id;
        auto* a = templatesMenu->addAction(t.name, this, [this, id]() { applyTemplate(id); });
        a->setToolTip(t.description);
    }
    templatesMenu->addSeparator();
    templatesMenu->addAction("From a Library Node: right-click it in the graph "
                             "› Convert to Custom Shader")
        ->setEnabled(false);
    templatesButton->setMenu(templatesMenu);
    hl->addWidget(templatesButton);
    // Library mode: what this library includes.
    includesButton = headerButton(QString(), "Includes", "Libraries this library uses", header);
    includesButton->setPopupMode(QToolButton::InstantPopup);
    auto* includesMenu = new QMenu(includesButton);
    includesButton->setMenu(includesMenu);
    connect(includesMenu, &QMenu::aboutToShow, this, [this, includesMenu]() {
        includesMenu->clear();
        const ShaderLibrary* lib = document ? document->shaderLibrary(libraryName) : nullptr;
        if (!lib)
            return;
        const QStringList before = lib->includes;
        if (document->shaderLibraries.size() < 2)
            includesMenu->addAction("No other libraries")->setEnabled(false);
        for (const auto& other : document->shaderLibraries) {
            if (other.name == libraryName)
                continue;
            auto* a = includesMenu->addAction(other.name + QStringLiteral(".lib.glsl"));
            a->setCheckable(true);
            a->setChecked(before.contains(other.name));
            const QString name = other.name;
            connect(a, &QAction::toggled, this, [this, before, name](bool on) {
                QStringList after = before;
                if (on)
                    after.append(name);
                else
                    after.removeAll(name);
                stack->push(new ShaderLibraryIncludesCommand(document, libraryName, before, after));
            });
        }
    });
    hl->addWidget(includesButton);
    autoButton = headerButton(QString(), "Auto", "Compile 400 ms after typing stops", header);
    autoButton->setCheckable(true);
    autoButton->setChecked(QSettings().value("shaderEditor/autoCompile", true).toBool());
    connect(autoButton, &QToolButton::toggled, this, [this](bool on) {
        QSettings().setValue("shaderEditor/autoCompile", on);
        if (on)
            debounce->start();
    });
    hl->addWidget(autoButton);
    compileButton = headerButton(":/icons/play.svg", "Compile", "Compile (Ctrl+Enter)", header);
    connect(compileButton, &QToolButton::clicked, this, [this]() {
        commit();
        editor->setFocus();
    });
    hl->addWidget(compileButton);
    auto* helpButton = headerButton(QString(), "?", "What shader code can use", header);
    connect(helpButton, &QToolButton::clicked, this, [this, helpButton]() { showApiHelp(helpButton); });
    hl->addWidget(helpButton);
    layout->addWidget(header);

    hint = new QLabel("Changes apply everywhere this shader is used.", this);
    hint->setObjectName("ShaderEditorHint");
    hint->setContentsMargins(8, 2, 8, 2);
    hint->setVisible(!QSettings().value("shaderEditor/hintShown", false).toBool());
    layout->addWidget(hint);

    // The declarations the interface generates, read-only, folded.
    declarationsToggle = new QToolButton(this);
    declarationsToggle->setObjectName("ShaderEditorDeclarationsToggle");
    declarationsToggle->setCheckable(true);
    declarationsToggle->setAutoRaise(true);
    declarationsToggle->setToolButtonStyle(Qt::ToolButtonTextOnly);
    // A long list of names is cut, not allowed to widen the code column
    // (and squeeze the Interface pane); the full list is the tooltip.
    declarationsToggle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    declarationsToggle->setMinimumWidth(0);
    declarations = new QPlainTextEdit(this);
    declarations->setObjectName("ShaderEditorDeclarations");
    declarations->setReadOnly(true);
    declarations->setLineWrapMode(QPlainTextEdit::NoWrap);
    declarations->setMaximumHeight(120);
    declarations->setVisible(false);
    connect(declarationsToggle, &QToolButton::toggled, this, [this](bool open) {
        declarations->setVisible(open);
        refreshDeclarations();
    });

    // The code over its problems; the problems fold down to their header.
    splitter = new QSplitter(Qt::Vertical, this);
    splitter->setObjectName("ShaderEditorSplitter");
    splitter->setChildrenCollapsible(false);
    // The code column: the generated declarations (folded) over the code.
    auto* code = new QWidget(splitter);
    auto* codeLayout = new QVBoxLayout(code);
    codeLayout->setContentsMargins(0, 0, 0, 0);
    codeLayout->setSpacing(0);
    codeLayout->addWidget(declarationsToggle);
    codeLayout->addWidget(declarations);
    editor = new CodeEditor(code);
    highlighter = new GlslHighlighter(editor->document());
    findBar = new FindBar(editor, code);
    codeLayout->addWidget(findBar);
    codeLayout->addWidget(editor, 1);
    problemsSection = new ProblemsWidget(splitter);
    splitter->addWidget(code);
    splitter->addWidget(problemsSection);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 0);
    // The interface (shader.json) to the right of the code.
    columns = new QSplitter(Qt::Horizontal, this);
    columns->setObjectName("ShaderEditorColumns");
    columns->setChildrenCollapsible(false);
    columns->addWidget(splitter);
    // It scrolls on its own: a long form mustn't push the code's Problems
    // section out of the panel.
    auto* interfaceScroll = new QScrollArea(columns);
    interfaceScroll->setObjectName("ShaderEditorInterface");
    interfaceScroll->setWidgetResizable(true);
    interfaceScroll->setFrameShape(QFrame::NoFrame);
    interfaceScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    interfaceScroll->setMinimumWidth(240);
    interfacePanel = new ShaderInterfaceWidget(interfaceScroll);
    interfaceScroll->setWidget(interfacePanel);
    // Sized and padded to fit its form (fitInterfacePane).
    this->interfaceScroll = interfaceScroll;
    interfacePanel->installEventFilter(this);
    interfaceScroll->verticalScrollBar()->installEventFilter(this);
    columns->addWidget(interfaceScroll);
    columns->setStretchFactor(0, 1);
    columns->setStretchFactor(1, 0);
    columns->setSizes({700, 320});
    layout->addWidget(columns, 1);
    connect(problemsSection, &ProblemsWidget::lineActivated, this,
            &ShaderEditorWidget::goToLine);
    // A problem in an included library: open it there.
    connect(problemsSection, &ProblemsWidget::libraryLineActivated, this,
            [this](const QString& name, int line) {
                if (!document || !document->shaderLibrary(name))
                    return;
                if (name != libraryName)
                    showLibrary(name);
                if (line > 0)
                    goToLine(line);
            });
    // Picking an item in the Interface highlights where the code uses it.
    connect(interfacePanel, &ShaderInterfaceWidget::itemSelected, this,
            [this](const QString& itemId) {
                QList<QPair<int, int>> ranges;
                if (current && current->shader) {
                    const QString code = editor->toPlainText();
                    for (const auto& name :
                         shadersource::codeNamesFor(current->shader->definition, itemId))
                        ranges += shadersource::findIdentifier(code, name);
                }
                editor->setUsageRanges(ranges);
                if (graph && !nodeId.isEmpty() && !itemId.isEmpty())
                    emit probeRequested(graph, nodeId, itemId);
            });
    connect(problemsSection, &ProblemsWidget::interfaceItemActivated, interfacePanel,
            &ShaderInterfaceWidget::selectItem);
    connect(problemsSection, &ProblemsWidget::expandedChanged, this,
            &ShaderEditorWidget::fitProblems);
    fitProblems(problemsSection->isExpanded());
    declarations->setFont(editor->font());
    new GlslHighlighter(declarations->document());

    debounce = new QTimer(this);
    debounce->setSingleShot(true);
    debounce->setInterval(kDebounceMs);
    connect(debounce, &QTimer::timeout, this, [this]() {
        if (autoButton->isChecked())
            commit();
    });
    connect(editor, &QPlainTextEdit::textChanged, this, [this]() {
        if (settingText || (!current && libraryName.isEmpty()))
            return;
        debounce->start();
    });
    connect(editor, &CodeEditor::compileRequested, this, &ShaderEditorWidget::commit);
    connect(editor, &CodeEditor::findRequested, findBar, &FindBar::open);
    connect(editor, &CodeEditor::focusLost, this, &ShaderEditorWidget::commit);

    clear();
}

bool ShaderEditorWidget::eventFilter(QObject* watched, QEvent* event)
{
    const auto type = event->type();
    if ((watched == interfacePanel && type == QEvent::LayoutRequest) ||
        (watched == interfaceScroll->verticalScrollBar() &&
         (type == QEvent::Show || type == QEvent::Hide)))
        fitInterfacePane();
    return QWidget::eventFilter(watched, event);
}

void ShaderEditorWidget::fitInterfacePane()
{
    // The same gap either side of the fields: on the right the scroll bar,
    // when it shows, is part of it.
    constexpr int kPadding = 12;
    auto* bar = interfaceScroll->verticalScrollBar();
    const int barWidth = interfaceScroll->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    const int right = bar->isVisible() ? qMax(2, kPadding - barWidth) : kPadding;
    if (auto* layout = interfacePanel->layout()) {
        const QMargins m = layout->contentsMargins();
        if (m.right() != right || m.left() != kPadding)
            layout->setContentsMargins(kPadding, m.top(), right, m.bottom());
    }
    // Never narrower than the form (and the scroll bar), or its right edge
    // would be cut off.
    interfaceScroll->setMinimumWidth(
        qMax(240, interfacePanel->minimumSizeHint().width() + barWidth + 2));
}

void ShaderEditorWidget::setDocument(const TextureDocumentPtr& doc, QUndoStack* undoStack)
{
    if (document)
        disconnect(document.data(), nullptr, this, nullptr);
    document = doc;
    stack = undoStack;
    interfacePanel->setDocument(doc, undoStack);
    clear();
    if (!document)
        return;
    connect(document.data(), &TextureDocument::shaderChanged, this,
            &ShaderEditorWidget::onShaderChanged);
    connect(document.data(), &TextureDocument::textureRemoved, this,
            [this](const TextureProjectPtr& t) {
                if (t == current)
                    clear();
                else if (t == graph)
                    showShader(current, TextureProjectPtr(), QString());
            });
    connect(document.data(), &TextureDocument::textureAdded, this,
            [this](const TextureProjectPtr&) { refreshHeader(); });
    connect(document.data(), &TextureDocument::shaderLibraryRenamed, this,
            [this](const QString& from, const QString& to) {
                if (libraryName == from)
                    libraryName = to;
            });
    connect(document.data(), &TextureDocument::shaderLibrariesChanged, this,
            &ShaderEditorWidget::onLibrariesChanged);
}

void ShaderEditorWidget::clear()
{
    debounce->stop();
    current.reset();
    graph.reset();
    nodeId.clear();
    libraryName.clear();
    shaderProblems.clear();
    includesButton->setVisible(false);
    templatesButton->setVisible(true);
    interfaceScroll->setVisible(true);
    settingText = true;
    editor->setPlainText(QString());
    settingText = false;
    editor->setReadOnly(true);
    editor->setProblems({});
    problemsSection->setProblems(QString(), {});
    interfacePanel->showShader({});
    title->setText("No shader");
    contextLabel->setText("Select a shader node, or add one with Add Custom Shader.");
    addButton->setVisible(false);
    compileButton->setEnabled(false);
    templatesButton->setEnabled(false);
    declarationsToggle->setVisible(false);
    declarations->setVisible(false);
}

void ShaderEditorWidget::showShader(const TextureProjectPtr& shader,
                                    const TextureProjectPtr& contextGraph,
                                    const QString& contextNode)
{
    if (!shader || !shader->isShader() || !shader->shader) {
        clear();
        return;
    }
    if (shader != current || !libraryName.isEmpty())
        commit(); // what was typed for the previous shader or library
    const bool sameShader = shader == current && libraryName.isEmpty();
    libraryName.clear();
    includesButton->setVisible(false);
    templatesButton->setVisible(true);
    interfaceScroll->setVisible(true);
    current = shader;
    graph = contextGraph;
    nodeId = contextNode;
    editor->setReadOnly(false);
    compileButton->setEnabled(true);
    templatesButton->setEnabled(true);
    declarationsToggle->setVisible(true);
    declarations->setVisible(declarationsToggle->isChecked());
    if (!sameShader) {
        settingText = true;
        editor->setPlainText(shader->shader->code);
        settingText = false;
        editor->document()->clearUndoRedoStacks();
        editor->setProblems({});
    }
    interfacePanel->showShader(shader);
    refreshHeader();
    refreshDeclarations();
    if (!hint->isHidden())
        QSettings().setValue("shaderEditor/hintShown", true);
}

void ShaderEditorWidget::showLibrary(const QString& name)
{
    if (!document || !document->shaderLibrary(name)) {
        clear();
        return;
    }
    if (name != libraryName)
        commit();
    const bool same = name == libraryName;
    current.reset();
    graph.reset();
    nodeId.clear();
    shaderProblems.clear();
    libraryName = name;
    editor->setReadOnly(false);
    compileButton->setEnabled(true);
    addButton->setVisible(false);
    templatesButton->setVisible(false);
    declarationsToggle->setVisible(false);
    declarations->setVisible(false);
    interfaceScroll->setVisible(false);
    interfacePanel->showShader({});
    includesButton->setVisible(true);
    if (!same) {
        settingText = true;
        editor->setPlainText(document->shaderLibrary(name)->code);
        settingText = false;
        editor->document()->clearUndoRedoStacks();
    }
    // Completion: the API and GLSL (a library sees no shader's interface).
    QList<CodeEditor::Completion> completions;
    for (const auto& e : shadersource::apiReference())
        completions.append({e.name, e.signature});
    for (const auto& w : highlighter->glslWords())
        completions.append({w, QString()});
    editor->setCompletions(completions);
    highlighter->setDeclaredNames({});
    onLibrariesChanged();
}

void ShaderEditorWidget::onLibrariesChanged()
{
    if (libraryName.isEmpty() || !document)
        return;
    const ShaderLibrary* lib = document->shaderLibrary(libraryName);
    if (!lib) {
        clear();
        return;
    }
    title->setText(lib->name + QStringLiteral(".lib.glsl"));
    int users = 0;
    for (const auto& t : document->textures)
        if (t->isShader() && t->shader)
            for (const auto& inc : t->shader->includes)
                users += inc.name == lib->name;
    contextLabel->setText(
        users == 0 ? QStringLiteral("— shared library, not included by any shader yet")
                   : QStringLiteral("— shared library, included by %1 shader%2")
                         .arg(users)
                         .arg(users == 1 ? "" : "s"));
    includesButton->setText((lib->includes.isEmpty()
                                 ? QStringLiteral("Includes: none")
                                 : QStringLiteral("Includes: ") +
                                       lib->includes.join(QStringLiteral(", "))) +
                            QStringLiteral("  ▾"));
    // Undo or redo changed the code: show it, keeping the cursor's line.
    if (lib->code != editor->toPlainText()) {
        debounce->stop();
        const int line = editor->textCursor().blockNumber() + 1;
        settingText = true;
        editor->setPlainText(lib->code);
        settingText = false;
        editor->goToLine(line);
    }
    refreshLibraryProblems();
}

void ShaderEditorWidget::refreshLibraryProblems()
{
    const auto problems = shadersource::validateLibrary(libraryName, document->shaderLibraries);
    QList<ShaderProblem> own;
    for (const auto& p : problems)
        if (p.library == libraryName)
            own.append(p);
    editor->setProblems(own);
    problemsSection->setProblems(libraryName, problems);
}

void ShaderEditorWidget::refreshHeader()
{
    if (!current)
        return;
    title->setText(current->name);
    QString context;
    TextureNodePtr node = graph ? graph->getNodeById(nodeId) : TextureNodePtr();
    if (graph && node)
        context = QStringLiteral("— editing in %1 › node '%2'").arg(graph->name, node->title);
    else if (graph)
        context = QStringLiteral("— standalone preview, not used in %1").arg(graph->name);
    else
        context = QStringLiteral("— standalone preview");
    contextLabel->setText(context);
    addButton->setVisible(graph && !node);
}

void ShaderEditorWidget::refreshDeclarations()
{
    if (!current || !current->shader)
        return;
    const ShaderDefinition& def = current->shader->definition;
    QStringList names;
    QSet<QString> declared;
    for (const auto& in : def.inputs) {
        names << in.name;
        declared << in.name << in.name + QStringLiteral("_connected");
    }
    for (const auto& p : def.params) {
        // Text parameters have no uniform: nothing to use in code.
        if (p.type == PropType::String || p.type == PropType::Unknown)
            continue;
        names << QStringLiteral("prop_") + p.name;
        declared << QStringLiteral("prop_") + p.name;
    }
    highlighter->setDeclaredNames(declared);

    // Completion: this shader's names, the TextureLab API, then GLSL.
    QList<CodeEditor::Completion> completions;
    for (const auto& in : def.inputs) {
        completions.append({in.name, QStringLiteral("sampler2D · input ") + in.displayLabel()});
        completions.append({in.name + QStringLiteral("_connected"),
                            QStringLiteral("bool · is something wired into ") + in.name});
    }
    for (const auto& p : def.params)
        if (p.type != PropType::String && p.type != PropType::Unknown)
            completions.append({QStringLiteral("prop_") + p.name,
                                p.typeName() + QStringLiteral(" · parameter ") + p.displayLabel()});
    completions.append({QStringLiteral("uv"), QStringLiteral("vec2 · this pixel, 0-1")});
    for (const auto& e : shadersource::apiReference())
        completions.append({e.name, e.signature});
    for (const auto& w : highlighter->glslWords())
        completions.append({w, QString()});
    editor->setCompletions(completions);

    const QString summary = names.isEmpty() ? QStringLiteral("nothing declared yet")
                                            : names.join(QStringLiteral(" · "));
    declarationsToggle->setText(
        (declarationsToggle->isChecked() ? QStringLiteral("▾ generated: ")
                                         : QStringLiteral("▸ generated: ")) +
        summary);
    declarationsToggle->setToolTip(names.join("\n"));
    if (declarations->isVisible())
        declarations->setPlainText(
            QStringLiteral("// Generated from the Interface panel (read-only).\n"
                           "// Also available: uv, _seed, _textureSize, randomFloat(),\n"
                           "// sampleGradient(), evalCurve().\n") +
            def.declarations().trimmed());
}

void ShaderEditorWidget::onShaderChanged(const TextureProjectPtr& shader, bool interfaceChanged)
{
    if (shader != current)
        return;
    if (interfaceChanged) {
        refreshHeader();
        refreshDeclarations();
    }
    // Undo or redo changed the code: show it, keeping the cursor's line.
    if (shader->shader->code != editor->toPlainText()) {
        debounce->stop();
        const int line = editor->textCursor().blockNumber() + 1;
        settingText = true;
        editor->setPlainText(shader->shader->code);
        settingText = false;
        editor->goToLine(line);
    }
}

void ShaderEditorWidget::setProblems(const QList<ShaderProblem>& problems)
{
    if (!libraryName.isEmpty())
        return; // a library's problems are its own (refreshLibraryProblems)
    shaderProblems = problems;
    // Underlines only for the shader's own lines; included libraries'
    // problems are listed, and open the library.
    QList<ShaderProblem> own;
    for (const auto& p : problems)
        if (p.library.isEmpty())
            own.append(p);
    editor->setProblems(own);
    problemsSection->setProblems(current ? current->name : QString(), problems);
}

void ShaderEditorWidget::fitProblems(bool expanded)
{
    const int total = qMax(splitter->height(), 200);
    if (expanded) {
        problemsSection->setMaximumHeight(QWIDGETSIZE_MAX);
        const int section = qMin(140, total / 3);
        splitter->setSizes({total - section, section});
    }
    else {
        // Only the header row: the code takes the rest.
        const int header = problemsSection->headerHeight();
        problemsSection->setMaximumHeight(header);
        splitter->setSizes({total - header, header});
    }
}

void ShaderEditorWidget::goToLine(int line)
{
    editor->goToLine(line);
}

void ShaderEditorWidget::applyTemplate(const QString& id)
{
    if (!current || !current->shader || !document || !stack)
        return;
    const auto t = shadersource::shaderTemplate(id);
    commit();
    const auto& data = *current->shader;
    if (data.code == t.code && data.definition == t.definition)
        return;
    const auto answer = QMessageBox::question(
        this, "Use Template",
        QString("Replace the code and interface of \"%1\" with the %2 template?\n\n"
                "Every node using this shader changes. You can undo this.")
            .arg(current->name, t.name));
    if (answer != QMessageBox::Yes)
        return;
    stack->beginMacro(QString("Use %1 Template").arg(t.name));
    stack->push(new ShaderDefinitionCommand(document, current, data.definition, t.definition,
                                            QString("Use %1 Template").arg(t.name)));
    stack->push(new ShaderCodeCommand(document, current, current->shader->code, t.code));
    stack->endMacro();
    editor->setFocus();
}

void ShaderEditorWidget::showApiHelp(QWidget* anchor)
{
    auto* popup = new QFrame(this, Qt::Popup);
    popup->setObjectName("ShaderApiHelp");
    popup->setAttribute(Qt::WA_DeleteOnClose);
    auto* l = new QVBoxLayout(popup);
    l->setContentsMargins(0, 0, 0, 0);
    auto* browser = new QTextBrowser(popup);
    browser->setObjectName("ShaderApiHelpText");
    browser->setOpenLinks(false);
    l->addWidget(browser);

    const QString mono = ThemeManager::instance().theme().font("mono").family();
    auto code = [&](const QString& text) {
        return QStringLiteral("<code style=\"font-family:'%1'\">%2</code>")
            .arg(mono, text.toHtmlEscaped());
    };
    QString html = QStringLiteral("<h3>Shader code</h3>"
                                  "<p>Write %1 and return the output color. The code "
                                  "is GLSL that runs on WebGL2 and desktop.</p>"
                                  "<p>From the Interface panel: an input %2 is a "
                                  "sampler2D, read with %3, and %4 says whether "
                                  "anything is wired in. A parameter %5 is %6.</p>"
                                  "<h3>TextureLab API</h3><table cellspacing=6>")
                       .arg(code("vec4 process(vec2 uv)"), code("image"),
                            code("texture(image, uv)"), code("image_connected"),
                            code("scale"), code("prop_scale"));
    for (const auto& e : shadersource::apiReference()) {
        if (e.name == QLatin1String("process"))
            continue;
        html += QStringLiteral("<tr><td>%1</td><td>%2</td></tr>")
                    .arg(code(e.signature), e.doc.toHtmlEscaped());
    }
    html += QStringLiteral("</table><p>Ctrl+Space completes names. Ctrl+F finds and "
                           "replaces. Ctrl+Enter compiles. Ctrl+/ comments lines.</p>");
    browser->setHtml(html);

    popup->resize(780, 480);
    QPoint pos = anchor->mapToGlobal(QPoint(anchor->width(), anchor->height()));
    pos.rx() -= popup->width();
    popup->move(pos);
    popup->show();
}

void ShaderEditorWidget::focusCode()
{
    editor->setFocus();
}

void ShaderEditorWidget::commit()
{
    debounce->stop();
    if (!libraryName.isEmpty() && document && stack) {
        const ShaderLibrary* lib = document->shaderLibrary(libraryName);
        const QString text = editor->toPlainText();
        if (lib && text != lib->code)
            stack->push(new ShaderLibraryCodeCommand(document, libraryName, lib->code, text));
        return;
    }
    if (!current || !current->shader || !document || !stack)
        return;
    const QString text = editor->toPlainText();
    if (text == current->shader->code)
        return;
    stack->push(new ShaderCodeCommand(document, current, current->shader->code, text));
}
