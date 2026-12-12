#pragma once

#include <QSet>
#include <QString>
#include <QStringList>

// File names for one export run (spec §A7.8). The pattern's tokens:
// ${project} the document, ${texture} the texture, ${name} the output.
// Names are unique across the whole run, so exporting every texture can't
// overwrite one output with another; later duplicates are numbered.
class ExportNamer {
public:
    // The pattern with its tokens filled in, before any numbering.
    static QString expand(const QString& pattern, const QString& project,
                          const QString& texture, const QString& output);

    // A name not used before in this run (case-insensitively, since Windows
    // and macOS file systems are), without extension.
    QString claim(const QString& baseName);

    // "a.png → a_2.png" for every name that had to be numbered.
    QStringList renamed() const { return renamedList; }

private:
    QSet<QString> used;
    QStringList renamedList;
};
