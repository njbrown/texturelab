#pragma once

// GLSL highlighting for the shader editor: keywords, types, built-ins, the
// TextureLab API (randomFloat, sampleGradient, …), numbers, comments,
// preprocessor lines, and the names the shader's interface declares.

#include <QRegularExpression>
#include <QSet>
#include <QSyntaxHighlighter>
#include <QTextCharFormat>

class GlslHighlighter : public QSyntaxHighlighter {
    Q_OBJECT

public:
    explicit GlslHighlighter(QTextDocument* document);

    // prop_<name>, <input>, <input>_connected: shown as declared names.
    void setDeclaredNames(const QSet<QString>& names);

protected:
    void highlightBlock(const QString& text) override;

private:
    void applyTheme();

    QSet<QString> keywords, types, builtins, api, declared;

public:
    // GLSL keywords, types and built-in functions, for completion.
    QStringList glslWords() const
    {
        QStringList all;
        for (const auto* set : {&keywords, &types, &builtins})
            all += QStringList(set->begin(), set->end());
        return all;
    }
    QTextCharFormat keywordFormat, typeFormat, builtinFormat, functionFormat,
        numberFormat, commentFormat, preprocessorFormat, declaredFormat;
};
