#include "propertieswidget.h"
#include "textureinstancenode.h"
#include <QHBoxLayout>
#include <QPushButton>
#include "../../models.h"
#include "../../props.h"
#include "../../undo/undocommands.h"
#include "accordionwidget.h"
#include "curvepropwidget.h"
#include "propwidgets.h"
#include "../themedicon.h"

#include <QGridLayout>
#include <QLabel>
#include <QMenu>
#include <QRegularExpression>
#include <QTimer>
#include <QUndoStack>
#include <QToolButton>
#include <QVBoxLayout>

PropertiesWidget::PropertiesWidget() : QWidget()
{
    setObjectName("PropertiesPanel"); // for QSS scoping (app.qss.in)
    displayMode = PropertyDisplayMode::None;

    textureChannelProp = new EnumProp();
    textureChannelProp->displayName = "Texture Channel";
    textureChannelProp->values = {"None",      "Albedo", "Normal", "Metalness",
                                  "Roughness", "Height", "Alpha", "AO"};
    textureChannelProp->setValue(0);

    randomSeedProp = new IntProp();
    randomSeedProp->displayName = "Random Seed";
    randomSeedProp->minValue = 0;
    randomSeedProp->maxValue = 50;
    randomSeedProp->step = 1;
    randomSeedProp->setValue(0);

    frameTitleProp = new StringProp();
    frameTitleProp->displayName = "Title";
    frameColorProp = new ColorProp();
    frameColorProp->displayName = "Color";
    commentTextProp = new StringProp();
    commentTextProp->displayName = "Text";

    auto layout = new QVBoxLayout(this);
    layout->addStretch(1);
    this->setLayout(layout);
}

PropertiesWidget::~PropertiesWidget()
{
    // The widgets point at the props below: delete them first.
    qDeleteAll(findChildren<QWidget*>(Qt::FindDirectChildrenOnly));
    delete textureChannelProp;
    qDeleteAll(portChannelProps);
    delete randomSeedProp;
    delete frameTitleProp;
    delete frameColorProp;
    delete commentTextProp;
}

// Helper: push PropertyChangeCommand if undoStack is set; otherwise apply directly.
// The value is applied before calling this (first-redo pattern).
// The renderer must be passed through: marking a node dirty doesn't render it,
// something has to call TextureRenderer::update() to kick the render loop, and
// on undo/redo there's no propertyUpdated signal to do it.
static void pushPropChange(QUndoStack* stack, TextureNodePtr node,
                            TextureProjectPtr project,
                            TextureRenderer* renderer,
                            const QString& propName,
                            QVariant oldVal, QVariant newVal)
{
    if (stack)
        stack->push(new PropertyChangeCommand(
            node, project, renderer, propName, oldVal, newVal));
}

QVariant PropertiesWidget::takePropBaseline(Prop* prop,
                                            const QVariant& newValue)
{
    QVariant oldValue = propBaselines.value(prop, newValue);
    propBaselines[prop] = newValue;

    return oldValue;
}

void PropertiesWidget::syncPropBaselines()
{
    for (auto it = propBaselines.begin(); it != propBaselines.end(); ++it)
        it.value() = it.key()->getValue();
}

QWidget* PropertiesWidget::createPropWidget(Prop* prop,
                                            const TextureNodePtr& node)
{
    auto editor = createPropEditor(prop, node);
    if (editor && project && TextureVariable::isExposable(prop))
        return wrapWithVariableLink(editor, prop, node);
    return editor;
}

QWidget* PropertiesWidget::wrapWithVariableLink(QWidget* editor, Prop* prop,
                                                const TextureNodePtr& node)
{
    auto var = project->variableForProp(node->id, prop->name);

    // The button overlays the right end of the editor's label row: both sit
    // in one grid cell, so the editor keeps its layout and disabling it (for
    // a linked prop) leaves the button usable.
    auto container = new QWidget();
    auto grid = new QGridLayout(container);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->addWidget(editor, 0, 0);

    auto button = new QToolButton(container);
    button->setObjectName("VariableLinkButton");
    button->setPopupMode(QToolButton::InstantPopup);
    button->setIcon(themedToolIcon(":/icons/link.svg"));
    button->setIconSize(QSize(12, 12));
    button->setProperty("linked", !!var);
    if (var) {
        button->setText(var->displayName());
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        button->setToolTip(QString("Driven by variable \"%1\". Edit it in the "
                                   "Variables tab.")
                               .arg(var->displayName()));
        editor->setEnabled(false);
    }
    else {
        button->setToolButtonStyle(Qt::ToolButtonIconOnly);
        button->setToolTip("Expose as a texture variable");
    }
    // Top-right, in the label row (prop widgets have ~9px top margin).
    grid->addWidget(button, 0, 0, Qt::AlignTop | Qt::AlignRight);
    button->setContentsMargins(0, 0, 0, 0);
    grid->setAlignment(button, Qt::AlignTop | Qt::AlignRight);

    auto menu = new QMenu(button);
    QString nodeId = node->id;
    QString propName = prop->name;
    // Menu actions rebuild this panel, which deletes the button; do the work
    // after the menu has closed.
    auto later = [this](std::function<void()> fn) {
        QTimer::singleShot(0, this, fn);
    };

    if (var) {
        QString varId = var->id;
        menu->addAction("Go to Variable", this, [=]() {
            emit variableActivated(varId);
        });
        menu->addAction("Unlink", this, [=]() {
            later([=]() {
                auto n = project->getNodeById(nodeId);
                if (n)
                    unlinkProp(n, n->getProp(propName));
            });
        });
    }
    else {
        menu->addAction("Expose as New Variable", this, [=]() {
            later([=]() {
                auto n = project->getNodeById(nodeId);
                if (n)
                    exposeProp(n, n->getProp(propName));
            });
        });
        auto linkMenu = menu->addMenu("Link to Variable");
        for (const auto& candidate : project->variables) {
            if (!candidate->accepts(prop))
                continue;
            QString varId = candidate->id;
            linkMenu->addAction(candidate->displayName(), this, [=]() {
                later([=]() {
                    auto n = project->getNodeById(nodeId);
                    if (n)
                        linkProp(n, n->getProp(propName), varId);
                });
            });
        }
        linkMenu->setEnabled(!linkMenu->isEmpty());
        if (linkMenu->isEmpty())
            linkMenu->setTitle("Link to Variable (none compatible)");
    }
    button->setMenu(menu);

    return container;
}

void PropertiesWidget::exposeProp(const TextureNodePtr& node, Prop* prop)
{
    if (!node || !prop || !project ||
        project->variableForProp(node->id, prop->name))
        return;

    VariablesEdit edit(project, renderer,
                       QString("Expose %1").arg(prop->displayName));
    auto name = variables::uniqueName(variables::sanitizeName(prop->displayName),
                                      project->variableNames());
    auto var = TextureVariable::createFromProp(prop, name, prop->displayName);
    if (!var)
        return;
    var->links.append({node->id, prop->name});
    project->variables.append(var);
    if (undoStack)
        undoStack->push(edit.finish());

    refreshFromModel();
    emit variablesChanged();
    emit variableActivated(var->id);
}

void PropertiesWidget::linkProp(const TextureNodePtr& node, Prop* prop,
                                const QString& variableId)
{
    auto var = project ? project->getVariableById(variableId) : nullptr;
    if (!node || !prop || !var || !var->accepts(prop) ||
        project->variableForProp(node->id, prop->name))
        return;

    VariablesEdit edit(project, renderer,
                       QString("Link %1 to %2")
                           .arg(prop->displayName, var->displayName()));
    edit.touchProp(node->id, prop->name);
    var->links.append({node->id, prop->name});
    // The prop takes the variable's value.
    var->writeTo(prop);
    project->markNodeAsDirty(node);
    if (undoStack)
        undoStack->push(edit.finish());

    refreshFromModel();
    emit propertyUpdated(prop->name, prop->getValue());
    emit variablesChanged();
}

void PropertiesWidget::unlinkProp(const TextureNodePtr& node, Prop* prop)
{
    auto var = (node && prop && project)
                   ? project->variableForProp(node->id, prop->name)
                   : nullptr;
    if (!var)
        return;

    VariablesEdit edit(project, renderer,
                       QString("Unlink %1").arg(prop->displayName));
    var->links.removeAll(VariableLink{node->id, prop->name});
    if (undoStack)
        undoStack->push(edit.finish());

    refreshFromModel();
    emit variablesChanged();
}

QWidget* PropertiesWidget::createPropEditor(Prop* prop,
                                            const TextureNodePtr& node)
{
    propBaselines[prop] = prop->getValue();

    switch (prop->type) {
    case PropType::Float: {
        auto widget = new FloatPropWidget();
        widget->setProp((FloatProp*)prop);
        propWidgets.append(widget);
        connect(widget, &FloatPropWidget::valueChanged, [=](double value) {
            QVariant oldVal = takePropBaseline(prop, value);
            node->setProp(prop->name, value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, value);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, value);
        });
        return widget;
    }
    case PropType::Bool: {
        auto widget = new BoolPropWidget();
        widget->setProp((BoolProp*)prop);
        propWidgets.append(widget);
        connect(widget, &BoolPropWidget::valueChanged, [=](bool value) {
            QVariant oldVal = takePropBaseline(prop, value);
            node->setProp(prop->name, value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, value);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, value);
        });
        return widget;
    }
    case PropType::Int: {
        auto widget = new IntPropWidget();
        widget->setProp((IntProp*)prop);
        propWidgets.append(widget);
        connect(widget, &IntPropWidget::valueChanged, [=](long value) {
            QVariant oldVal = takePropBaseline(prop, (int)value);
            node->setProp(prop->name, (int)value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, (int)value);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, (int)value);
        });
        return widget;
    }
    case PropType::Enum: {
        auto widget = new EnumPropWidget();
        widget->setProp((EnumProp*)prop);
        propWidgets.append(widget);
        connect(widget, &EnumPropWidget::valueChanged, [=](int value) {
            QVariant oldVal = takePropBaseline(prop, value);
            node->setProp(prop->name, value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, value);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, value);
        });
        return widget;
    }
    case PropType::Color: {
        auto widget = new ColorPropWidget();
        widget->setProp((ColorProp*)prop);
        propWidgets.append(widget);
        // Picker preview: render it, but the baseline stays at the pre-pick
        // value so the commit below records one step from there.
        connect(widget, &ColorPropWidget::valuePreviewed, [=](const QColor& value) {
            node->setProp(prop->name, value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, value);
        });
        connect(widget, &ColorPropWidget::valueChanged, [=](const QColor& value) {
            QVariant oldVal = takePropBaseline(prop, value);
            node->setProp(prop->name, value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, value);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, value);
        });
        return widget;
    }
    case PropType::Gradient: {
        auto widget = new GradientPropWidget();
        widget->setProp((GradientProp*)prop);
        propWidgets.append(widget);
        connect(widget, &GradientPropWidget::valuePreviewed, [=](const Gradient& value) {
            QVariant newVal = QVariant::fromValue(value);
            node->setProp(prop->name, newVal);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, newVal);
        });
        connect(widget, &GradientPropWidget::valueChanged, [=](const Gradient& value) {
            QVariant newVal = QVariant::fromValue(value);
            QVariant oldVal = takePropBaseline(prop, newVal);
            node->setProp(prop->name, newVal);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, newVal);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, newVal);
        });
        return widget;
    }
    case PropType::Image: {
        auto widget = new ImagePropWidget();
        widget->setProp((ImageProp*)prop);
        propWidgets.append(widget);
        connect(widget, &ImagePropWidget::valueChanged, [=](const QString& value) {
            QVariant oldVal = takePropBaseline(prop, value);
            node->setProp(prop->name, value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, value);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, value);
        });
        return widget;
    }
    case PropType::String: {
        auto widget = new StringPropWidget();
        widget->setProp((StringProp*)prop);
        propWidgets.append(widget);
        connect(widget, &StringPropWidget::valueChanged, [=](const QString& value) {
            QVariant oldVal = takePropBaseline(prop, value);
            node->setProp(prop->name, value);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, value);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, value);
        });
        return widget;
    }
    case PropType::Curve: {
        auto widget = new CurvePropWidget((CurveProp*)prop);
        propWidgets.append(widget);
        connect(widget, &CurvePropWidget::valueChanged, [=](const Curve& value) {
            QVariant newVal = QVariant::fromValue(value);
            QVariant oldVal = takePropBaseline(prop, newVal);
            node->setProp(prop->name, newVal);
            project->markNodeAsDirty(node);
            emit propertyUpdated(prop->name, newVal);
            pushPropChange(undoStack, node, project, renderer, prop->name, oldVal, newVal);
        });
        return widget;
    }
    default:
        return nullptr;
    }
}

void PropertiesWidget::setSelectedNode(const TextureNodePtr& node)
{
    // clear current properties first, then assign (clearSelection resets selectedNode)
    this->clearSelection();
    this->selectedNode = node;

    auto layout = (QVBoxLayout*)this->layout();

    // A shader node: its shader, a way into its code, and why any of its
    // ports or values are being ignored (interface drift).
    // A graph texture used as a node: the same, with a way into the texture.
    if (node->isTextureInstance()) {
        auto* instance = static_cast<TextureInstanceNode*>(node.data());
        const bool graph = instance->refersToGraph();
        auto* row = new QWidget(this);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        auto* name = new QLabel(QStringLiteral("%1  %2")
                                    .arg(graph ? QStringLiteral("▣") : QStringLiteral("</>"),
                                         node->title),
                                row);
        name->setObjectName("PropSectionTitle");
        rowLayout->addWidget(name, 1);
        auto* edit = new QPushButton(graph ? "Open Texture" : "Edit Code", row);
        edit->setEnabled(instance->isBound());
        connect(edit, &QPushButton::clicked, this, [this, node, graph]() {
            if (graph)
                emit openTextureRequested(node);
            else
                emit editShaderRequested(node);
        });
        rowLayout->addWidget(edit);
        layout->addWidget(row);
        QStringList warnings = instance->driftWarnings();
        if (instanceErrorFor)
            if (const QString error = instanceErrorFor(node); !error.isEmpty())
                warnings.prepend(error);
        for (const auto& warning : warnings) {
            auto* w = new QLabel(QStringLiteral("⚠ ") + warning, this);
            w->setObjectName("PropWarning");
            w->setWordWrap(true);
            layout->addWidget(w);
        }
        if (instance->hasDrift()) {
            auto* clean = new QPushButton("Clean Up", this);
            clean->setToolTip("Remove the connections and values kept for ports and "
                              "parameters the texture no longer has.");
            connect(clean, &QPushButton::clicked, this,
                    [this, node]() { emit cleanUpRequested(node); });
            layout->addWidget(clean);
        }
    }

    this->addBasePropsToLayout();

    // sort all props by insertion order
    QList<Prop*> sortedProps = node->props.values();
    std::sort(sortedProps.begin(), sortedProps.end(),
              [](Prop* a, Prop* b) { return a->order < b->order; });

    // ungrouped props first
    for (auto prop : sortedProps) {
        if (prop->group != nullptr)
            continue;
        auto widget = createPropWidget(prop, node);
        if (widget)
            layout->addWidget(widget);
    }

    // then each group as a collapsible accordion
    for (auto group : node->propertyGroups) {
        auto accordion =
            new AccordionWidget(group->name, group->collapsed, this);
        for (auto prop : group->props) {
            auto widget = createPropWidget(prop, node);
            if (widget)
                accordion->addWidget(widget);
        }
        layout->addWidget(accordion);
    }

    layout->addStretch(1);
}

// The channel an output is named after ("Base Color", "metallic", "AO"...).
static TextureChannel channelForName(const QString& label)
{
    QString n = label.toLower();
    n.remove(QRegularExpression("[^a-z]"));
    static const QList<QPair<TextureChannel, QStringList>> names = {
        {TextureChannel::Albedo, {"albedo", "basecolor", "basecolour", "color", "colour", "diffuse"}},
        {TextureChannel::Normal, {"normal", "normalmap"}},
        {TextureChannel::Metalness, {"metalness", "metallic", "metal"}},
        {TextureChannel::Roughness, {"roughness", "rough"}},
        {TextureChannel::Height, {"height", "displacement", "heightmap"}},
        {TextureChannel::Alpha, {"alpha", "opacity"}},
        {TextureChannel::AO, {"ao", "ambientocclusion", "occlusion"}}};
    for (const auto& [ch, list] : names)
        if (list.contains(n))
            return ch;
    return TextureChannel::None;
}

void PropertiesWidget::addBasePropsToLayout()
{
    auto layout = (QVBoxLayout*)this->layout();

    // Texture channel: one for each output port of a node that has several.
    const QStringList ports = selectedNode->outputs.isEmpty()
                                  ? QStringList{QStringLiteral("output")}
                                  : selectedNode->outputs;
    const auto& channels = this->project->textureChannels;
    // Several outputs (a material used as a node, say): one row per output
    // in a section of its own, open only when one is in use, with a button
    // that assigns them all by their names.
    AccordionWidget* section = nullptr;
    if (ports.size() > 1) {
        bool assigned = false;
        for (const auto& ref : channels)
            assigned = assigned || ref.node == selectedNode->id;
        section = new AccordionWidget("Texture Channels", !assigned, this);
        QList<QPair<TextureChannel, QString>> matches;
        for (const auto& port : ports)
            if (const auto ch = channelForName(selectedNode->outputLabel(port));
                ch != TextureChannel::None)
                matches.append({ch, port});
        if (!matches.isEmpty()) {
            auto* byName = new QPushButton("Assign by Output Names", this);
            byName->setToolTip("Albedo, Normal, Roughness... each output to the channel "
                               "it's named after");
            connect(byName, &QPushButton::clicked, this, [this, matches]() {
                // Deferred: assigning rebuilds this panel, button included.
                QTimer::singleShot(0, this, [this, matches, node = selectedNode]() {
                    if (node != selectedNode)
                        return;
                    if (undoStack)
                        undoStack->beginMacro("Assign Channels by Name");
                    for (const auto& [ch, port] : matches)
                        emit textureChannelUpdated(ch, node, port);
                    if (undoStack)
                        undoStack->endMacro();
                });
            });
            section->addWidget(byName);
        }
        layout->addWidget(section);
    }
    for (int i = 0; i < ports.size(); ++i) {
        const QString port = ports[i];
        // The props outlive their widgets (deleted later), so they're kept
        // and reused.
        EnumProp* prop = textureChannelProp;
        if (ports.size() > 1) {
            while (portChannelProps.size() <= i) {
                auto* extra = new EnumProp();
                extra->values = textureChannelProp->values;
                portChannelProps.append(extra);
            }
            prop = portChannelProps[i];
            prop->displayName = selectedNode->outputLabel(port);
        }
        int channelVal = 0;
        for (auto it = channels.begin(); it != channels.end(); ++it) {
            if (it.value() == ChannelRef(selectedNode->id, port)) {
                channelVal = int(it.key());
                break;
            }
        }
        prop->setValue(channelVal);

        auto widget = new EnumPropWidget();
        widget->setProp(prop);
        propWidgets.append(widget);
        connect(widget, &EnumPropWidget::valueChanged, [=](int value) {
            emit this->textureChannelUpdated((TextureChannel)value, this->selectedNode, port);
        });
        if (section)
            section->addWidget(widget);
        else
            layout->addWidget(widget);
    }

    randomSeedProp->setValue((int)this->selectedNode->randomSeed);
    // On a @texture node it's added to every seed inside (spec §A6.1).
    randomSeedProp->displayName =
        selectedNode->isTextureInstance() ? "Seed Offset" : "Random Seed";

    auto seedWidget = new IntPropWidget();
    seedWidget->setProp(randomSeedProp);
    connect(seedWidget, &IntPropWidget::valueChanged, [=](int value) {
        long oldSeed = this->selectedNode->randomSeed;
        this->selectedNode->randomSeed = value;
        this->project->markNodeAsDirty(this->selectedNode);
        emit this->propertyUpdated("randomSeed", value);
        if (undoStack)
            undoStack->push(new RandomSeedChangeCommand(
                this->selectedNode, this->project, renderer, oldSeed, value));
    });
    layout->addWidget(seedWidget);
}

void PropertiesWidget::setSelectedFrame(const FramePtr& frame)
{
    this->clearSelection();
    if (!frame)
        return;

    this->selectedFrame = frame;
    displayMode = PropertyDisplayMode::Frame;

    auto layout = (QVBoxLayout*)this->layout();

    auto titleLabel = new QLabel("Frame");
    titleLabel->setObjectName("PropSectionTitle"); // styled in app.qss.in
    layout->addWidget(titleLabel);

    frameTitleProp->value = frame->text;
    auto titleWidget = new StringPropWidget();
    titleWidget->setProp(frameTitleProp);
    propWidgets.append(titleWidget);

    connect(titleWidget, &StringPropWidget::valueChanged, [=](const QString& value) {
        if (undoStack) {
            QString oldTitle = frame->text;
            QColor  oldColor = frame->color;
            frame->text = value;
            emit framePropertyChanged(frame);
            undoStack->push(new EditFrameCommand(
                frame, project, scene, oldTitle, oldColor, value, oldColor));
        } else {
            frame->text = value;
            emit framePropertyChanged(frame);
        }
    });
    layout->addWidget(titleWidget);

    frameColorProp->value = frame->color;
    auto colorWidget = new ColorPropWidget();
    colorWidget->setProp(frameColorProp);
    propWidgets.append(colorWidget);

    // Color before the current pick; previews change frame->color live.
    auto colorBaseline = std::make_shared<QColor>(frame->color);
    connect(colorWidget, &ColorPropWidget::valuePreviewed, [=](const QColor& color) {
        frame->color = color;
        emit framePropertyChanged(frame);
    });
    connect(colorWidget, &ColorPropWidget::valueChanged, [=](const QColor& color) {
        if (undoStack) {
            QString oldTitle = frame->text;
            QColor  oldColor = *colorBaseline;
            *colorBaseline = color;
            frame->color = color;
            emit framePropertyChanged(frame);
            undoStack->push(new EditFrameCommand(
                frame, project, scene, oldTitle, oldColor, oldTitle, color));
        } else {
            frame->color = color;
            emit framePropertyChanged(frame);
        }
    });
    layout->addWidget(colorWidget);

    layout->addStretch(1);
}

void PropertiesWidget::setSelectedComment(const CommentPtr& comment)
{
    this->clearSelection();
    if (!comment)
        return;

    this->selectedComment = comment;
    displayMode = PropertyDisplayMode::Comment;

    auto layout = (QVBoxLayout*)this->layout();

    auto titleLabel = new QLabel("Comment");
    titleLabel->setObjectName("PropSectionTitle"); // styled in app.qss.in
    layout->addWidget(titleLabel);

    commentTextProp->value = comment->text;
    auto textWidget = new StringPropWidget();
    textWidget->setProp(commentTextProp);
    textWidget->setMultiline(true);
    propWidgets.append(textWidget);

    connect(textWidget, &StringPropWidget::valueChanged, [=](const QString& value) {
        if (undoStack) {
            QString oldText = comment->text;
            comment->text = value;
            emit commentPropertyChanged(comment);
            undoStack->push(new EditCommentCommand(comment, project, scene, oldText, value));
        } else {
            comment->text = value;
            emit commentPropertyChanged(comment);
        }
    });
    layout->addWidget(textWidget);

    layout->addStretch(1);
}

void PropertiesWidget::refreshFromModel()
{
    if (!project)
        return;

    if (selectedNode) {
        auto node = project->getNodeById(selectedNode->id);
        if (node)
            setSelectedNode(node);
        else
            clearSelection();
    }
    else if (selectedFrame) {
        auto frame = project->frames.value(selectedFrame->id);
        if (frame)
            setSelectedFrame(frame);
        else
            clearSelection();
    }
    else if (selectedComment) {
        auto comment = project->comments.value(selectedComment->id);
        if (comment)
            setSelectedComment(comment);
        else
            clearSelection();
    }
}

void PropertiesWidget::clearSelection()
{
    displayMode = PropertyDisplayMode::None;
    shownScene.clear();
    sceneDocument.clear();
    selectedNode.clear();
    selectedFrame.clear();
    selectedComment.clear();

    auto layout = this->layout();

    // clear widget
    for (auto widget : propWidgets) {
        widget->hide();
        widget->deleteLater();
    }

    // remove all other items (todo: delete them)
    while (layout->count() > 0) {
        auto item = layout->itemAt(0);
        layout->removeItem(item);

        auto widget = item->widget();
        if (widget)
            widget->deleteLater();
    }

    propWidgets.clear();
    // the props these pointed at may belong to a node that's going away
    propBaselines.clear();
}

void PropertiesWidget::setProject(const TextureProjectPtr& project)
{
    this->project = project;
}

void PropertiesWidget::setScene(NgScenePtr ngScene)
{
    scene = ngScene;
}

void PropertiesWidget::setUndoStack(QUndoStack* stack)
{
    undoStack = stack;
}

void PropertiesWidget::setTextureRenderer(TextureRenderer* renderer)
{
    this->renderer = renderer;
}