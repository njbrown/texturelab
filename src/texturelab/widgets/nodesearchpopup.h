#pragma once

#include <QFrame>
#include <QListWidget>

class Library;
class QLineEdit;

// Shader: a @texture node using an existing shader texture (the item name
// is its texture id). NewShader: "Custom Shader", a new shader texture and a
// node using it.
enum class PopupItemType { Node, Frame, Comment, Shader, NewShader, Texture };

class NodeSearchPopup : public QFrame {
    Q_OBJECT

public:
    NodeSearchPopup(QWidget* parent = nullptr);

    void setLibrary(Library* lib);
    // The document's shader textures, as (texture id, name), listed after
    // "Custom Shader". Rebuilds the list.
    void setShaderTextures(const QList<QPair<QString, QString>>& shaders);
    // The graph textures that can be used as nodes here, as (id, name).
    void setGraphTextures(const QList<QPair<QString, QString>>& graphs);
    void show(const QPoint& pos);
    void hide();

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void filterList(const QString& text);
    void selectItem(int index);
    QString getSelectedItemName() const;
    PopupItemType getSelectedItemType() const;

    Library* library = nullptr;
    QList<QPair<QString, QString>> shaders;
    QList<QPair<QString, QString>> graphs;
    QLineEdit* searchInput;
    QListWidget* itemList;
    QPoint showPosition;

signals:
    void itemSelected(const QString& itemName, PopupItemType type,
                      const QPoint& position);
};
