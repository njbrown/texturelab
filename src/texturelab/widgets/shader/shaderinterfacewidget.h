#pragma once

// The Interface panel (spec §B5), the right side of the Shader Editor: the
// editor for a shader's shader.json.
// Inputs, Parameters and Outputs, each item's fields below the list, the
// output clamp and the WebGL2 budget meter.
//
// Every change applies at once as a ShaderDefinitionCommand: the
// declarations regenerate, the shader recompiles and every node using it
// rebuilds its ports and props. A change that would make the interface
// invalid (a duplicate or reserved name, a default out of range, over
// budget) isn't applied; the panel says why.

#include "document.h"

#include <QPointer>
#include <QWidget>
#include <memory>
#include <vector>

class Prop;
class QCheckBox;
class QFormLayout;
class QLabel;
class QToolButton;
class QTreeWidget;
class QTreeWidgetItem;
class QUndoStack;

class ShaderInterfaceWidget : public QWidget {
    Q_OBJECT

public:
    explicit ShaderInterfaceWidget(QWidget* parent = nullptr);

    void setDocument(const TextureDocumentPtr& document, QUndoStack* stack);
    void showShader(const TextureProjectPtr& shader);
    TextureProjectPtr shader() const { return current; }
    void selectItem(const QString& itemId);

signals:
    // An input, parameter or output (its id) was picked; empty for none.
    void itemSelected(const QString& itemId);

private:
    enum class Kind { Input, Param, Output };

    void refresh();
    void rebuildTree();
    void rebuildForm();
    // An input's standalone preview source.
    void addPreviewRow(const QString& inputId);
    // Validates and pushes. False (and the reason shown) when invalid.
    bool apply(const ShaderDefinition& after, const QString& text,
               const QString& mergeKey = QString());
    void addInput();
    void addParam(PropType::Value type);
    void addOutput();
    // Pushes `after`, with `code` as the shader's code in the same undo step
    // when it differs.
    bool applyWithCode(const ShaderDefinition& after, const QString& code, const QString& text);
    void removeSelected();
    void moveSelected(int delta);
    QString selectedId() const;
    Kind kindOf(const QString& id) const;

    TextureDocumentPtr document;
    QPointer<QUndoStack> stack;
    TextureProjectPtr current;
    // What the form was built from: it's rebuilt only when that changes
    // from elsewhere (undo), not under the user's typing.
    QString formItemId;
    bool applying = false;

    QLabel* title;
    QTreeWidget* tree;
    QTreeWidgetItem* inputsSection = nullptr;
    QTreeWidgetItem* paramsSection = nullptr;
    QTreeWidgetItem* outputsSection = nullptr;
    QToolButton* addInputButton;
    QToolButton* addParamButton;
    QToolButton* addOutputButton;
    QToolButton* removeButton;
    QToolButton* upButton;
    QToolButton* downButton;
    QWidget* form;
    QFormLayout* formLayout;
    QCheckBox* clamp;
    // The shared libraries the shader includes (§B3.4): a checkable menu.
    QToolButton* includesButton;
    QLabel* budget;
    QLabel* error;
    std::vector<std::unique_ptr<Prop>> formProps;
};
