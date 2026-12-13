#include "shaderinterfacewidget.h"
#include "package/assetstore.h"
#include <QColorDialog>

#include "shadertexture.h"
#include "undo/documentcommands.h"
#include "widgets/properties/curvepropwidget.h"
#include "widgets/properties/propwidgets.h"
#include "widgets/themedicon.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>
#include <QVBoxLayout>

namespace {

constexpr int IdRole = Qt::UserRole + 1;

const QList<PropType::Value> kParamTypes = {
    PropType::Float, PropType::Int,      PropType::Bool,  PropType::Color, PropType::Enum,
    PropType::Gradient, PropType::Curve, PropType::Image, PropType::String};

QString typeLabel(PropType::Value t)
{
    switch (t) {
    case PropType::Float: return "Float";
    case PropType::Int: return "Integer";
    case PropType::Bool: return "Toggle";
    case PropType::Color: return "Color";
    case PropType::Enum: return "Choice";
    case PropType::Gradient: return "Gradient";
    case PropType::Curve: return "Curve";
    case PropType::Image: return "Image";
    case PropType::String: return "Text (no uniform)";
    default: return "?";
    }
}

QToolButton* barButton(const QString& icon, const QString& text, const QString& tip,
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

ShaderInterfaceWidget::ShaderInterfaceWidget(QWidget* parent) : QWidget(parent)
{
    auto* layout = new QVBoxLayout(this);
    // Room either side, so fields don't touch the pane's edge or its scroll bar.
    layout->setContentsMargins(12, 6, 12, 8);
    layout->setSpacing(4);

    title = new QLabel(this);
    title->setObjectName("PropSectionTitle");
    layout->addWidget(title);

    auto* bar = new QHBoxLayout();
    bar->setSpacing(2);
    addInputButton = barButton(":/icons/plus.svg", "Input", "Add an input port", this);
    connect(addInputButton, &QToolButton::clicked, this, &ShaderInterfaceWidget::addInput);
    bar->addWidget(addInputButton);
    addParamButton = barButton(":/icons/plus.svg", "Parameter", "Add a parameter", this);
    addParamButton->setPopupMode(QToolButton::InstantPopup);
    auto* typeMenu = new QMenu(addParamButton);
    for (auto t : kParamTypes)
        typeMenu->addAction(typeLabel(t), this, [this, t]() { addParam(t); });
    addParamButton->setMenu(typeMenu);
    bar->addWidget(addParamButton);
    addOutputButton = barButton(":/icons/plus.svg", "Output",
                                QStringLiteral("Add an output (up to %1)")
                                    .arg(ShaderDefinition::kMaxOutputs),
                                this);
    connect(addOutputButton, &QToolButton::clicked, this, &ShaderInterfaceWidget::addOutput);
    bar->addWidget(addOutputButton);
    bar->addStretch(1);
    upButton = barButton(QString(), "▲", "Move up", this);
    connect(upButton, &QToolButton::clicked, this, [this]() { moveSelected(-1); });
    bar->addWidget(upButton);
    downButton = barButton(QString(), "▼", "Move down", this);
    connect(downButton, &QToolButton::clicked, this, [this]() { moveSelected(1); });
    bar->addWidget(downButton);
    removeButton = barButton(":/icons/trash.svg", QString(), "Remove (Delete)", this);
    connect(removeButton, &QToolButton::clicked, this, &ShaderInterfaceWidget::removeSelected);
    bar->addWidget(removeButton);
    layout->addLayout(bar);

    tree = new QTreeWidget(this);
    tree->setHeaderHidden(true);
    tree->setColumnCount(2);
    tree->setRootIsDecorated(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    tree->setMinimumHeight(120);
    layout->addWidget(tree, 1);
    connect(tree, &QTreeWidget::currentItemChanged, this, [this]() {
        if (!applying)
            rebuildForm();
        emit itemSelected(selectedId());
    });
    // Clicking the selected item again shows its uses again (typing since
    // cleared them).
    connect(tree, &QTreeWidget::itemClicked, this,
            [this]() { emit itemSelected(selectedId()); });

    form = new QWidget(this);
    formLayout = new QFormLayout(form);
    formLayout->setContentsMargins(0, 4, 0, 4);
    formLayout->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    layout->addWidget(form);

    error = new QLabel(this);
    error->setObjectName("ShaderInterfaceError");
    error->setWordWrap(true);
    error->setVisible(false);
    layout->addWidget(error);

    includesButton = new QToolButton(this);
    includesButton->setObjectName("ShaderInterfaceIncludes");
    includesButton->setPopupMode(QToolButton::InstantPopup);
    includesButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    includesButton->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    includesButton->setToolTip("Shader libraries this shader's code can use. Their "
                               "code goes before the shader's, in dependency order.");
    auto* includesMenu = new QMenu(includesButton);
    includesButton->setMenu(includesMenu);
    connect(includesMenu, &QMenu::aboutToShow, this, [this, includesMenu]() {
        includesMenu->clear();
        if (!current || !document)
            return;
        const QStringList included = current->shader->definition.includes;
        if (document->shaderLibraries.isEmpty())
            includesMenu->addAction("No shader libraries yet: Project panel › "
                                    "New Shader Library")
                ->setEnabled(false);
        for (const auto& lib : document->shaderLibraries) {
            auto* a = includesMenu->addAction(lib.name + QStringLiteral(".lib.glsl"));
            a->setCheckable(true);
            a->setChecked(included.contains(lib.name));
            const QString name = lib.name;
            connect(a, &QAction::toggled, this, [this, name](bool on) {
                if (!current)
                    return;
                auto def = current->shader->definition;
                if (on && !def.includes.contains(name))
                    def.includes.append(name);
                else if (!on)
                    def.includes.removeAll(name);
                apply(def, on ? "Include Shader Library" : "Remove Shader Include");
            });
        }
        // Includes whose library is gone: uncheck to drop them.
        for (const auto& name : included) {
            if (document->shaderLibrary(name))
                continue;
            auto* a = includesMenu->addAction(name + QStringLiteral(" (missing)"));
            a->setCheckable(true);
            a->setChecked(true);
            connect(a, &QAction::toggled, this, [this, name](bool) {
                auto def = current->shader->definition;
                def.includes.removeAll(name);
                apply(def, "Remove Shader Include");
            });
        }
    });
    layout->addWidget(includesButton);

    clamp = new QCheckBox("Clamp output to 0–1", this);
    clamp->setToolTip("Built-in nodes clamp. Off lets values beyond 1 through "
                      "(they may be quantised on some web devices).");
    connect(clamp, &QCheckBox::toggled, this, [this](bool on) {
        if (!current || applying)
            return;
        auto def = current->shader->definition;
        def.clampOutput = on;
        apply(def, on ? "Clamp Shader Output" : "Unclamp Shader Output");
    });
    layout->addWidget(clamp);

    budget = new QLabel(this);
    budget->setObjectName("ShaderInterfaceBudget");
    budget->setToolTip("WebGL2 guarantees: shaders stay within these so the file "
                       "renders on every device.");
    layout->addWidget(budget);

    showShader({});
}

void ShaderInterfaceWidget::setDocument(const TextureDocumentPtr& doc, QUndoStack* undoStack)
{
    if (document)
        disconnect(document.data(), nullptr, this, nullptr);
    document = doc;
    stack = undoStack;
    showShader({});
    if (!document)
        return;
    connect(document.data(), &TextureDocument::shaderChanged, this,
            [this](const TextureProjectPtr& shader, bool interfaceChanged) {
                if (shader == current && interfaceChanged)
                    refresh();
            });
    connect(document.data(), &TextureDocument::textureRemoved, this,
            [this](const TextureProjectPtr& t) {
                if (t == current)
                    showShader({});
            });
}

void ShaderInterfaceWidget::showShader(const TextureProjectPtr& shader)
{
    if (shader && (!shader->isShader() || !shader->shader))
        return showShader({});
    const bool changed = shader != current;
    current = shader;
    if (changed)
        formItemId.clear();
    refresh();
}

void ShaderInterfaceWidget::refresh()
{
    const bool on = !!current;
    for (QWidget* w : std::initializer_list<QWidget*>{addInputButton, addParamButton, removeButton,
                                                      upButton, downButton, tree, clamp,
                                                      includesButton})
        w->setEnabled(on);
    addOutputButton->setEnabled(on && current->shader->definition.outputs.size() <
                                          ShaderDefinition::kMaxOutputs);
    if (!on) {
        title->setText("Interface");
        tree->clear();
        inputsSection = paramsSection = outputsSection = nullptr;
        rebuildForm();
        budget->clear();
        includesButton->setText("Includes: none  ▾");
        error->setVisible(false);
        return;
    }
    const auto& def = current->shader->definition;
    title->setText(QStringLiteral("Interface — %1").arg(current->name));
    {
        QSignalBlocker block(clamp);
        clamp->setChecked(def.clampOutput);
    }
    includesButton->setText(QStringLiteral("Includes: ") +
                            (def.includes.isEmpty() ? QStringLiteral("none")
                                                    : def.includes.join(QStringLiteral(", "))) +
                            QStringLiteral("  ▾"));
    budget->setText(QStringLiteral("Uniforms %1 / %2   ·   Textures %3 / %4")
                        .arg(def.uniformVectors())
                        .arg(ShaderDefinition::kMaxUniformVectors)
                        .arg(def.samplers())
                        .arg(ShaderDefinition::kMaxSamplers));
    if (!current->shader->loadProblems.isEmpty()) {
        error->setText("The saved shader.json isn't valid, so this shader runs on an "
                       "empty interface until it's edited. See Problems.");
        error->setVisible(true);
    }
    rebuildTree();
    // The form follows the model unless it's what just changed it.
    if (!applying)
        rebuildForm();
}

void ShaderInterfaceWidget::rebuildTree()
{
    const QString selected = selectedId().isEmpty() ? formItemId : selectedId();
    QSignalBlocker block(tree);
    tree->clear();
    const auto& def = current->shader->definition;
    auto section = [&](const QString& text) {
        auto* item = new QTreeWidgetItem(tree, {text});
        item->setFlags(Qt::ItemIsEnabled);
        QFont f = item->font(0);
        f.setBold(true);
        item->setFont(0, f);
        item->setExpanded(true);
        return item;
    };
    QTreeWidgetItem* toSelect = nullptr;
    auto add = [&](QTreeWidgetItem* parent, const QString& id, const QString& name,
                   const QString& label, const QString& detail) {
        auto* item = new QTreeWidgetItem(parent, {label == name || label.isEmpty()
                                                      ? name
                                                      : QStringLiteral("%1  (%2)").arg(label, name),
                                                  detail});
        item->setData(0, IdRole, id);
        if (id == selected)
            toSelect = item;
    };
    inputsSection = section("Inputs");
    for (const auto& in : def.inputs)
        add(inputsSection, in.id, in.name, in.label, in.kind);
    paramsSection = section("Parameters");
    for (const auto& p : def.params)
        add(paramsSection, p.id, p.name, p.label, typeLabel(p.type).toLower());
    outputsSection = section("Outputs");
    for (const auto& out : def.outputs)
        add(outputsSection, out.id, out.name, out.label, out.kind);
    tree->expandAll();
    if (toSelect)
        tree->setCurrentItem(toSelect);
}

QString ShaderInterfaceWidget::selectedId() const
{
    auto* item = tree->currentItem();
    return item ? item->data(0, IdRole).toString() : QString();
}

ShaderInterfaceWidget::Kind ShaderInterfaceWidget::kindOf(const QString& id) const
{
    const auto& def = current->shader->definition;
    if (def.input(id))
        return Kind::Input;
    if (def.param(id))
        return Kind::Param;
    return Kind::Output;
}

void ShaderInterfaceWidget::selectItem(const QString& itemId)
{
    for (auto* section : {inputsSection, paramsSection, outputsSection}) {
        if (!section)
            continue;
        for (int i = 0; i < section->childCount(); ++i)
            if (section->child(i)->data(0, IdRole).toString() == itemId)
                tree->setCurrentItem(section->child(i));
    }
}

bool ShaderInterfaceWidget::apply(const ShaderDefinition& after, const QString& text,
                                  const QString& mergeKey)
{
    if (!current || !document || !stack)
        return false;
    const auto problems = after.validate();
    if (!problems.isEmpty()) {
        error->setText(problems.first().message);
        error->setVisible(true);
        return false;
    }
    error->setVisible(current->shader && !current->shader->loadProblems.isEmpty());
    if (after == current->shader->definition && current->shader->loadProblems.isEmpty())
        return true;
    applying = true;
    stack->push(new ShaderDefinitionCommand(document, current, current->shader->definition,
                                            after, text,
                                            mergeKey.isEmpty() ? QString()
                                                               : current->textureId + mergeKey));
    applying = false;
    return true;
}

void ShaderInterfaceWidget::addInput()
{
    if (!current)
        return;
    auto def = current->shader->definition;
    ShaderPort in;
    in.id = def.newId("i");
    in.name = def.uniqueName("input");
    in.label = in.name.left(1).toUpper() + in.name.mid(1);
    def.inputs.append(in);
    formItemId = in.id;
    if (apply(def, "Add Shader Input"))
        selectItem(in.id);
}

void ShaderInterfaceWidget::addParam(PropType::Value type)
{
    if (!current)
        return;
    auto def = current->shader->definition;
    ShaderParam p = def.newParam(type);
    def.params.append(p);
    formItemId = p.id;
    if (apply(def, "Add Shader Parameter"))
        selectItem(p.id);
}

bool ShaderInterfaceWidget::applyWithCode(const ShaderDefinition& after, const QString& code,
                                          const QString& text)
{
    if (!current || !stack)
        return false;
    if (code == current->shader->code)
        return apply(after, text);
    stack->beginMacro(text);
    const bool ok = apply(after, text);
    if (ok)
        stack->push(new ShaderCodeCommand(document, current, current->shader->code, code));
    stack->endMacro();
    return ok;
}

void ShaderInterfaceWidget::addOutput()
{
    if (!current)
        return;
    auto def = current->shader->definition;
    if (def.outputs.size() >= ShaderDefinition::kMaxOutputs)
        return;
    ShaderPort out;
    out.id = def.newId("o");
    out.name = def.uniqueName("output");
    out.label = out.name.left(1).toUpper() + out.name.mid(1);
    // Going from one output to two changes the code contract (spec §B3.6):
    // process() writes out_<name> instead of returning a value.
    QString code = current->shader->code;
    if (def.outputs.size() == 1)
        code = shadersource::toMultiOutputCode(code, def.outputs[0].name);
    def.outputs.append(out);
    formItemId = out.id;
    if (applyWithCode(def, code, "Add Shader Output"))
        selectItem(out.id);
}

void ShaderInterfaceWidget::removeSelected()
{
    const QString id = selectedId();
    if (!current || id.isEmpty())
        return;
    auto def = current->shader->definition;
    if (kindOf(id) == Kind::Output) {
        if (def.outputs.size() <= 1) {
            error->setText("A shader needs an output.");
            error->setVisible(true);
            return;
        }
        def.outputs.removeIf([&](const ShaderPort& p) { return p.id == id; });
        // Back to one output: process() returns it again.
        QString code = current->shader->code;
        if (def.outputs.size() == 1)
            code = shadersource::toSingleOutputCode(code, def.outputs[0].name);
        formItemId.clear();
        applyWithCode(def, code, "Remove Shader Output");
        return;
    }
    def.inputs.removeIf([&](const ShaderPort& p) { return p.id == id; });
    def.params.removeIf([&](const ShaderParam& p) { return p.id == id; });
    formItemId.clear();
    apply(def, "Remove from Shader Interface");
}

void ShaderInterfaceWidget::moveSelected(int delta)
{
    const QString id = selectedId();
    if (!current || id.isEmpty())
        return;
    auto def = current->shader->definition;
    auto move = [&](auto& list) {
        for (int i = 0; i < list.size(); ++i)
            if (list[i].id == id) {
                const int j = i + delta;
                if (j < 0 || j >= list.size())
                    return false;
                list.swapItemsAt(i, j);
                return true;
            }
        return false;
    };
    if (move(def.inputs) || move(def.params) || move(def.outputs)) {
        formItemId = id;
        apply(def, "Reorder Shader Interface");
        selectItem(id);
    }
}

void ShaderInterfaceWidget::addPreviewRow(const QString& inputId)
{
    // What feeds this input when the shader is previewed on its own (no
    // node in the graph uses it): nothing, a color, or a project image.
    const PreviewSource source = current->shader->definition.previewSource(inputId);
    auto* row = new QWidget(form);
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(0, 0, 0, 0);
    auto* box = new QComboBox(row);
    box->addItem("None", QString());
    box->addItem("Color", QStringLiteral("color"));
    if (document)
        for (const QString& assetId : document->assetIds())
            box->addItem("Image: " + document->assetName(assetId),
                         AssetStore::refForId(assetId));
    if (source.kind == PreviewSource::Color)
        box->setCurrentIndex(1);
    else if (source.kind == PreviewSource::Image) {
        const int i = box->findData(source.image);
        if (i >= 0)
            box->setCurrentIndex(i);
        else {
            box->addItem("Image (missing)", source.image);
            box->setCurrentIndex(box->count() - 1);
        }
    }
    auto* swatch = new QToolButton(row);
    swatch->setObjectName("ShaderPreviewSwatch");
    swatch->setToolTip("Pick the preview color");
    swatch->setFixedSize(28, 22);
    swatch->setStyleSheet(QStringLiteral("background: %1;").arg(source.color.name())); // theme-exempt: the user's color
    swatch->setVisible(source.kind == PreviewSource::Color);
    h->addWidget(box, 1);
    h->addWidget(swatch);
    formLayout->addRow("Preview", row);
    row->setToolTip("Feeds this input when the shader is shown on its own, "
                    "with no node in the graph using it.");

    auto setSource = [this, inputId](const PreviewSource& s) {
        if (!current)
            return;
        auto def = current->shader->definition;
        def.setPreviewSource(inputId, s);
        apply(def, "Change Preview Input");
    };
    connect(box, &QComboBox::currentIndexChanged, this, [=]() {
        PreviewSource s;
        const QString data = box->currentData().toString();
        if (data == QLatin1String("color")) {
            s.kind = PreviewSource::Color;
            s.color = source.color;
        }
        else if (!data.isEmpty()) {
            s.kind = PreviewSource::Image;
            s.image = data;
        }
        swatch->setVisible(s.kind == PreviewSource::Color);
        setSource(s);
    });
    connect(swatch, &QToolButton::clicked, this, [=]() {
        const QColor c = QColorDialog::getColor(
            current->shader->definition.previewSource(inputId).color, this, "Preview Color");
        if (!c.isValid())
            return;
        PreviewSource s;
        s.kind = PreviewSource::Color;
        s.color = c;
        swatch->setStyleSheet(QStringLiteral("background: %1;").arg(c.name())); // theme-exempt: the user's color
        setSource(s);
    });
}

void ShaderInterfaceWidget::rebuildForm()
{
    while (formLayout->rowCount() > 0)
        formLayout->removeRow(0);
    formProps.clear();

    const QString id = selectedId();
    formItemId = id;
    removeButton->setEnabled(current && !id.isEmpty());
    upButton->setEnabled(current && !id.isEmpty());
    downButton->setEnabled(current && !id.isEmpty());
    if (!current || id.isEmpty()) {
        form->setVisible(false);
        return;
    }
    form->setVisible(true);
    const auto& def = current->shader->definition;
    const Kind kind = kindOf(id);

    // Name and label: every kind has them.
    auto* name = new QLineEdit(form);
    auto* label = new QLineEdit(form);
    QString nameText, labelText;
    if (kind == Kind::Input) {
        nameText = def.input(id)->name;
        labelText = def.input(id)->label;
    }
    else if (kind == Kind::Param) {
        nameText = def.param(id)->name;
        labelText = def.param(id)->label;
    }
    else {
        for (const auto& o : def.outputs)
            if (o.id == id) {
                nameText = o.name;
                labelText = o.label;
            }
    }
    name->setText(nameText);
    name->setToolTip(kind == Kind::Param
                         ? "The GLSL name: the code reads it as prop_<name>."
                         : "The GLSL name the code uses.");
    label->setText(labelText);
    label->setPlaceholderText(nameText);
    formLayout->addRow("Name", name);
    formLayout->addRow("Label", label);

    auto edit = [this, id](const QString& text, const QString& key,
                           const std::function<void(ShaderDefinition&)>& change) {
        if (!current)
            return false;
        auto def = current->shader->definition;
        change(def);
        return apply(def, text, key.isEmpty() ? QString() : id + key);
    };
    auto setName = [id](ShaderDefinition& d, const QString& v) {
        for (auto& p : d.inputs)
            if (p.id == id)
                p.name = v;
        for (auto& p : d.params)
            if (p.id == id)
                p.name = v;
        for (auto& p : d.outputs)
            if (p.id == id)
                p.name = v;
    };
    auto setLabel = [id](ShaderDefinition& d, const QString& v) {
        for (auto& p : d.inputs)
            if (p.id == id)
                p.label = v;
        for (auto& p : d.params)
            if (p.id == id)
                p.label = v;
        for (auto& p : d.outputs)
            if (p.id == id)
                p.label = v;
    };
    // A name only applies once it's whole (and valid); until then the field
    // keeps what was typed and the reason shows below.
    connect(name, &QLineEdit::editingFinished, this, [=]() {
        const QString v = name->text().trimmed();
        if (v == nameText)
            return;
        if (!current)
            return;
        // The code follows the rename, in the same undo step: a generated
        // name the code already uses mustn't turn into an error.
        const auto before = current->shader->definition;
        auto after = before;
        setName(after, v);
        const QString code = current->shader->code;
        const QString renamed = shadersource::renameInCode(code, before, after);
        bool renamedOk = false;
        if (renamed == code || !after.validate().isEmpty()) {
            renamedOk = apply(after, "Rename in Shader Interface");
        }
        else {
            stack->beginMacro("Rename in Shader Interface");
            renamedOk = apply(after, "Rename in Shader Interface");
            if (renamedOk)
                stack->push(new ShaderCodeCommand(document, current, code, renamed));
            stack->endMacro();
        }
        // The "In code" hint names the new name. (An invalid name keeps
        // what was typed, and the reason, instead.)
        if (renamedOk)
            QMetaObject::invokeMethod(this, &ShaderInterfaceWidget::rebuildForm,
                                      Qt::QueuedConnection);
    });
    connect(label, &QLineEdit::textEdited, this, [=](const QString& v) {
        edit("Relabel in Shader Interface", "label",
             [&](ShaderDefinition& d) { setLabel(d, v.trimmed()); });
    });

    if (kind == Kind::Input || kind == Kind::Output) {
        auto* kindBox = new QComboBox(form);
        kindBox->addItems({"color", "grayscale"});
        QString k;
        if (kind == Kind::Input)
            k = def.input(id)->kind;
        else
            for (const auto& o : def.outputs)
                if (o.id == id)
                    k = o.kind;
        kindBox->setCurrentText(k);
        formLayout->addRow("Kind", kindBox);
        connect(kindBox, &QComboBox::currentTextChanged, this, [=](const QString& v) {
            edit("Change Port Kind", QString(), [&](ShaderDefinition& d) {
                for (auto& p : d.inputs)
                    if (p.id == id)
                        p.kind = v;
                for (auto& p : d.outputs)
                    if (p.id == id)
                        p.kind = v;
            });
        });
        if (kind == Kind::Input) {
            auto* note = new QLabel(QStringLiteral("In code: texture(%1, uv), %1_connected")
                                        .arg(nameText),
                                    form);
            note->setObjectName("ShaderInterfaceNote");
            formLayout->addRow(QString(), note);
            addPreviewRow(id);
        }
        return;
    }

    // Parameters.
    const ShaderParam param = *def.param(id);
    auto* typeBox = new QComboBox(form);
    for (auto t : kParamTypes)
        typeBox->addItem(typeLabel(t), int(t));
    typeBox->setCurrentIndex(typeBox->findData(int(param.type)));
    formLayout->addRow("Type", typeBox);
    connect(typeBox, &QComboBox::currentIndexChanged, this, [=](int) {
        const auto t = PropType::Value(typeBox->currentData().toInt());
        edit("Change Parameter Type", QString(), [&](ShaderDefinition& d) {
            for (auto& p : d.params)
                if (p.id == id) {
                    p.type = t;
                    p.defaultValue = QJsonValue();
                    p.hasMin = p.hasMax = p.hasStep = false;
                    if (t == PropType::Enum && p.options.isEmpty())
                        p.options = {"A", "B"};
                }
        });
        QMetaObject::invokeMethod(this, &ShaderInterfaceWidget::rebuildForm,
                                  Qt::QueuedConnection);
    });

    auto* group = new QLineEdit(param.group, form);
    group->setPlaceholderText("(none)");
    formLayout->addRow("Group", group);
    connect(group, &QLineEdit::textEdited, this, [=](const QString& v) {
        edit("Change Parameter Group", "group", [&](ShaderDefinition& d) {
            for (auto& p : d.params)
                if (p.id == id)
                    p.group = v.trimmed();
        });
    });

    auto setParam = [=](const QString& text, const QString& key,
                        const std::function<void(ShaderParam&)>& change) {
        return edit(text, key, [&](ShaderDefinition& d) {
            for (auto& p : d.params)
                if (p.id == id)
                    change(p);
        });
    };

    if (param.type == PropType::Float || param.type == PropType::Int) {
        const bool isInt = param.type == PropType::Int;
        auto spin = [&](double value, const QString& field) {
            auto* s = new QDoubleSpinBox(form);
            s->setRange(-1e6, 1e6);
            s->setDecimals(isInt ? 0 : 3);
            s->setValue(value);
            s->setKeyboardTracking(false);
            connect(s, &QDoubleSpinBox::valueChanged, this, [=](double v) {
                setParam("Change Parameter Range", QString(), [&](ShaderParam& p) {
                    if (field == "min") {
                        p.hasMin = true;
                        p.min = v;
                        // Keep the default (and max) inside the range.
                        if (p.hasMax && p.max < v)
                            p.max = v;
                    }
                    else if (field == "max") {
                        p.hasMax = true;
                        p.max = v;
                        if (p.hasMin && p.min > v)
                            p.min = v;
                    }
                    else {
                        p.hasStep = true;
                        p.step = v;
                    }
                    if (p.defaultValue.isDouble()) {
                        double d = p.defaultValue.toDouble();
                        if (p.hasMin)
                            d = std::max(d, p.min);
                        if (p.hasMax)
                            d = std::min(d, p.max);
                        p.defaultValue = isInt ? QJsonValue(qint64(d)) : QJsonValue(d);
                    }
                });
                QMetaObject::invokeMethod(this, &ShaderInterfaceWidget::rebuildForm,
                                          Qt::QueuedConnection);
            });
            return s;
        };
        formLayout->addRow("Min", spin(param.hasMin ? param.min : 0, "min"));
        formLayout->addRow("Max", spin(param.hasMax ? param.max : (isInt ? 100 : 1), "max"));
        if (!isInt)
            formLayout->addRow("Step", spin(param.hasStep ? param.step : 0.01, "step"));
    }
    if (param.type == PropType::Enum) {
        auto* options = new QLineEdit(param.options.join(", "), form);
        options->setToolTip("Comma separated. The code reads the index (0, 1, …).");
        formLayout->addRow("Options", options);
        connect(options, &QLineEdit::editingFinished, this, [=]() {
            QStringList list;
            for (const auto& o : options->text().split(QLatin1Char(',')))
                if (!o.trimmed().isEmpty())
                    list << o.trimmed();
            if (list == param.options)
                return;
            setParam("Change Parameter Options", QString(),
                     [&](ShaderParam& p) { p.options = list; });
            QMetaObject::invokeMethod(this, &ShaderInterfaceWidget::rebuildForm,
                                      Qt::QueuedConnection);
        });
    }

    // The default, edited with the Properties panel's own widgets.
    Prop* prop = param.createProp();
    if (!prop)
        return;
    formProps.emplace_back(prop);
    prop->displayName = "Default";
    auto setDefault = [=]() {
        const QJsonValue v = prop->toJsonValue();
        setParam("Change Parameter Default", "default", [&](ShaderParam& p) {
            p.defaultValue = v;
        });
    };
    QWidget* w = nullptr;
    switch (param.type) {
    case PropType::Float: {
        auto* fw = new FloatPropWidget();
        fw->setProp(static_cast<FloatProp*>(prop));
        connect(fw, &FloatPropWidget::valueChanged, this, [=](float v) {
            prop->setValue(double(v));
            setDefault();
        });
        w = fw;
    } break;
    case PropType::Int: {
        auto* iw = new IntPropWidget();
        iw->setProp(static_cast<IntProp*>(prop));
        connect(iw, &IntPropWidget::valueChanged, this, [=](long v) {
            prop->setValue(qlonglong(v));
            setDefault();
        });
        w = iw;
    } break;
    case PropType::Bool: {
        auto* bw = new BoolPropWidget();
        bw->setProp(static_cast<BoolProp*>(prop));
        connect(bw, &BoolPropWidget::valueChanged, this, [=](bool v) {
            prop->setValue(v);
            setDefault();
        });
        w = bw;
    } break;
    case PropType::Color: {
        auto* cw = new ColorPropWidget();
        cw->setProp(static_cast<ColorProp*>(prop));
        connect(cw, &ColorPropWidget::valueChanged, this, [=](const QColor& v) {
            prop->setValue(v);
            setDefault();
        });
        w = cw;
    } break;
    case PropType::Enum: {
        auto* ew = new EnumPropWidget();
        ew->setProp(static_cast<EnumProp*>(prop));
        connect(ew, &EnumPropWidget::valueChanged, this, [=](int v) {
            prop->setValue(v);
            setDefault();
        });
        w = ew;
    } break;
    case PropType::String: {
        auto* sw = new StringPropWidget();
        sw->setProp(static_cast<StringProp*>(prop));
        connect(sw, &StringPropWidget::valueChanged, this, [=](const QString& v) {
            prop->setValue(v);
            setDefault();
        });
        w = sw;
    } break;
    case PropType::Gradient: {
        auto* gw = new GradientPropWidget();
        gw->setProp(static_cast<GradientProp*>(prop));
        connect(gw, &GradientPropWidget::valueChanged, this, [=](const Gradient& v) {
            prop->setValue(QVariant::fromValue(v));
            setDefault();
        });
        w = gw;
    } break;
    case PropType::Curve: {
        auto* cw = new CurvePropWidget(static_cast<CurveProp*>(prop));
        connect(cw, &CurvePropWidget::valueChanged, this, [=](const Curve& v) {
            prop->setValue(QVariant::fromValue(v));
            setDefault();
        });
        w = cw;
    } break;
    case PropType::Image: {
        auto* note = new QLabel("Set per node in Properties.", form);
        note->setObjectName("ShaderInterfaceNote");
        w = note;
    } break;
    default:
        break;
    }
    if (w) {
        w->setParent(form);
        formLayout->addRow(w);
    }
    auto* note = new QLabel(param.type == PropType::String
                                ? QStringLiteral("Not available in code: text has no uniform.")
                                : QStringLiteral("In code: prop_%1").arg(param.name),
                            form);
    note->setObjectName("ShaderInterfaceNote");
    formLayout->addRow(QString(), note);
}
