#include "exportnames.h"

QString ExportNamer::expand(const QString& pattern, const QString& project,
                            const QString& texture, const QString& output)
{
    // A texture or output name may hold characters a file name can't. The
    // pattern itself is the user's and left alone.
    auto clean = [](QString value) {
        static const QString bad = QStringLiteral("/\\:*?\"<>|");
        for (QChar& c : value)
            if (bad.contains(c) || c.unicode() < 32)
                c = QLatin1Char('_');
        return value;
    };
    QString name = pattern;
    name.replace(QLatin1String("${project}"), clean(project));
    name.replace(QLatin1String("${texture}"), clean(texture));
    name.replace(QLatin1String("${name}"), clean(output));
    return name;
}

QString ExportNamer::claim(const QString& baseName)
{
    QString unique = baseName;
    for (int n = 2; used.contains(unique.toLower()); ++n)
        unique = QStringLiteral("%1_%2").arg(baseName).arg(n);
    if (unique != baseName)
        renamedList << QStringLiteral("%1.png → %2.png").arg(baseName, unique);
    used.insert(unique.toLower());
    return unique;
}
