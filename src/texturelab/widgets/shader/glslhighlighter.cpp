#include "glslhighlighter.h"

#include "shadertexture.h"
#include "thememanager.h"
#include "tokens.h"

namespace {
QSet<QString> words(const char* list)
{
    const QStringList parts = QString::fromLatin1(list).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return QSet<QString>(parts.begin(), parts.end());
}
} // namespace

GlslHighlighter::GlslHighlighter(QTextDocument* document) : QSyntaxHighlighter(document)
{
    keywords = words("if else for while do break continue return discard switch case "
                     "default const uniform in out inout struct true false precision "
                     "highp mediump lowp flat smooth layout");
    types = words("void bool int uint float vec2 vec3 vec4 ivec2 ivec3 ivec4 uvec2 "
                  "uvec3 uvec4 bvec2 bvec3 bvec4 mat2 mat3 mat4 mat2x2 mat3x3 mat4x4 "
                  "sampler2D Gradient Curve");
    builtins = words("radians degrees sin cos tan asin acos atan sinh cosh tanh pow exp "
                     "log exp2 log2 sqrt inversesqrt abs sign floor trunc round ceil "
                     "fract mod modf min max clamp mix step smoothstep length distance "
                     "dot cross normalize reflect refract faceforward matrixCompMult "
                     "transpose determinant inverse lessThan lessThanEqual greaterThan "
                     "greaterThanEqual equal notEqual any all not texture textureLod "
                     "textureSize texelFetch dFdx dFdy fwidth isnan isinf");
    // The TextureLab API, as the preamble defines it.
    api = words("uv");
    for (const auto& e : shadersource::apiReference())
        api.insert(e.name);
    applyTheme();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this]() {
        applyTheme();
        rehighlight();
    });
}

void GlslHighlighter::applyTheme()
{
    const auto& theme = ThemeManager::instance().theme();
    keywordFormat.setForeground(theme.color(Tokens::SyntaxKeyword));
    typeFormat.setForeground(theme.color(Tokens::SyntaxType));
    builtinFormat.setForeground(theme.color(Tokens::SyntaxBuiltin));
    functionFormat.setForeground(theme.color(Tokens::SyntaxFunction));
    numberFormat.setForeground(theme.color(Tokens::SyntaxNumber));
    commentFormat.setForeground(theme.color(Tokens::SyntaxComment));
    preprocessorFormat.setForeground(theme.color(Tokens::SyntaxPreprocessor));
    declaredFormat.setForeground(theme.color(Tokens::SyntaxDeclared));
}

void GlslHighlighter::setDeclaredNames(const QSet<QString>& names)
{
    if (names == declared)
        return;
    declared = names;
    rehighlight();
}

void GlslHighlighter::highlightBlock(const QString& text)
{
    static const QRegularExpression identifier(QStringLiteral(R"(\b[A-Za-z_][A-Za-z0-9_]*\b)"));
    static const QRegularExpression number(
        QStringLiteral(R"(\b(\d+\.\d*|\.\d+|\d+)([eE][+-]?\d+)?[uUfF]?\b)"));

    if (text.trimmed().startsWith(QLatin1Char('#'))) {
        setFormat(0, int(text.size()), preprocessorFormat);
        return;
    }

    auto it = number.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        setFormat(int(m.capturedStart()), int(m.capturedLength()), numberFormat);
    }
    it = identifier.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        const QString w = m.captured();
        const int start = int(m.capturedStart()), length = int(m.capturedLength());
        if (keywords.contains(w))
            setFormat(start, length, keywordFormat);
        else if (types.contains(w))
            setFormat(start, length, typeFormat);
        else if (declared.contains(w))
            setFormat(start, length, declaredFormat);
        else if (builtins.contains(w) || api.contains(w))
            setFormat(start, length, builtinFormat);
    }

    // Comments last: they win over everything inside them.
    setCurrentBlockState(0);
    int start = 0;
    if (previousBlockState() != 1)
        start = int(text.indexOf(QLatin1String("/*")));
    while (start >= 0) {
        const int end = int(text.indexOf(QLatin1String("*/"), start == 0 && previousBlockState() == 1 ? 0 : start + 2));
        int length;
        if (end < 0) {
            setCurrentBlockState(1);
            length = int(text.size()) - start;
        }
        else {
            length = end - start + 2;
        }
        setFormat(start, length, commentFormat);
        start = int(text.indexOf(QLatin1String("/*"), start + length));
    }
    // Line comments outside block comments.
    int line = int(text.indexOf(QLatin1String("//")));
    while (line >= 0 && format(line) == commentFormat)
        line = int(text.indexOf(QLatin1String("//"), line + 2));
    if (line >= 0)
        setFormat(line, int(text.size()) - line, commentFormat);
}
