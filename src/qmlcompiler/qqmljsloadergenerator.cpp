// Copyright (C) 2016 The Qt Company Ltd.
// SPDX-License-Identifier: LicenseRef-Qt-Commercial OR GPL-3.0-only WITH Qt-GPL-exception-1.0
// Qt-Security score:critical reason:code-generation

#include "qqmljsloadergenerator_p.h"

#include <QtQml/qqmlprivate.h>
#include <QByteArray>
#include <QDir>
#include <QMap>
#include <QtCore/qhashfunctions.h>
#include <QtCore/qmath.h>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QList>
#include <QtEndian>
#include <QStack>
#include <QFileInfo>
#include <QSaveFile>

QT_BEGIN_NAMESPACE

/*!
 * \internal
 * Mangles \a str to be a unique C++ identifier. Characters that are invalid for C++ identifiers
 * are replaced by the pattern \c _0x<hex>_ where <hex> is the hexadecimal unicode
 * representation of the character. As identifiers with leading underscores followed by either
 * another underscore or a capital letter are reserved in C++, we also escape those, by escaping
 * the first underscore, using the above method.
 *
 * \note
 * Although C++11 allows for non-ascii (unicode) characters to be used in identifiers,
 * many compilers forgot to read the spec and do not implement this. Some also do not
 * implement C99 identifiers, because that is \e {at the implementation's discretion}. So,
 * we are stuck with plain old boring identifiers.
 */
QString mangledIdentifier(const QString &str)
{
    Q_ASSERT(!str.isEmpty());

    QString mangled;
    mangled.reserve(str.size());

    int i = 0;
    if (str.startsWith(QLatin1Char('_')) && str.size() > 1) {
        QChar ch = str.at(1);
        if (ch == QLatin1Char('_')
                || (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z'))) {
            mangled += QLatin1String("_0x5f_");
            ++i;
        }
    }

    for (int ei = str.size(); i != ei; ++i) {
        auto c = str.at(i).unicode();
        if ((c >= QLatin1Char('0') && c <= QLatin1Char('9'))
            || (c >= QLatin1Char('a') && c <= QLatin1Char('z'))
            || (c >= QLatin1Char('A') && c <= QLatin1Char('Z'))
            || c == QLatin1Char('_')) {
            mangled += QChar(c);
        } else {
            mangled += QLatin1String("_0x") + QString::number(c, 16) + QLatin1Char('_');
        }
    }

    return mangled;
}

QString qQmlJSSymbolNamespaceForPath(const QString &relativePath)
{
    QFileInfo fi(relativePath);
    QString symbol = fi.path();
    if (symbol.size() == 1 && symbol.startsWith(QLatin1Char('.'))) {
        symbol.clear();
    } else {
        symbol.replace(QLatin1Char('/'), QLatin1Char('_'));
        symbol += QLatin1Char('_');
    }
    symbol += fi.baseName();
    symbol += QLatin1Char('_');
    symbol += fi.completeSuffix();
    return mangledIdentifier(symbol);
}

static QString qtResourceNameForFile(const QString &fileName)
{
    QFileInfo fi(fileName);
    QString name = fi.completeBaseName();
    if (name.isEmpty())
        name = fi.fileName();
    for (auto &c : name) {
        if (!((c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9')))
            c = u'_';
    }
    return name;
}

bool qQmlJSGenerateLoader(const QStringList &compiledFiles, const QString &outputFileName,
                          const QStringList &resourceFileMappings, QString *errorString)
{
    QByteArray generatedLoaderCode;

    {
        QTextStream stream(&generatedLoaderCode);
        stream << "#include <QtQml/qqmlprivate.h>\n";
        stream << "#include <QtCore/qstring.h>\n\n";
        stream << "namespace QmlCacheGeneratedCode {\n";
        QMap<QString, QMap<QString, QString>> directories;
        for (const QString &source : compiledFiles) {
            QString path = QDir::cleanPath(source);
            if (!path.startsWith(u'/'))
                path.prepend(u'/');
            const auto split = path.lastIndexOf(u'/') + 1;
            const QString symbol = qQmlJSSymbolNamespaceForPath(source);
            directories[path.left(split)].insert(path.sliced(split), symbol);
            stream << "namespace " << symbol
                   << " { extern const QQmlPrivate::CachedQmlUnit unit; }\n";
        }
        stream << "}\nnamespace {\n";
        auto escape = [](QStringView value) {
            QString literal;
            for (QChar c : value) {
                if (c.unicode() < 32 || c.unicode() >= 127 || c == u'\\' || c == u'"')
                    literal += QStringLiteral("\\x%1\" u\"").arg(uint(c.unicode()), 4, 16, QLatin1Char('0'));
                else
                    literal += c;
            }
            return literal;
        };
        // Small directories use binary search. Larger ones get an immutable
        // index, built here so registration still costs one call per directory.
        auto indexSize = [](qsizetype count) -> uint {
            return count < 8 ? 0 : qNextPowerOfTwo(uint(count) * 2 - 1);
        };
        int id = 0;
        for (auto it = directories.cbegin(); it != directories.cend(); ++it) {
            const auto &files = it.value();
            if (const uint size = indexSize(files.size())) {
                QList<uint> table(size, 0);
                uint index = 0;
                for (auto file = files.cbegin(); file != files.cend(); ++file) {
                    uint bucket = QQmlPrivate::RegisterQmlUnitCacheHook::fileHash(file.key()) & (size - 1);
                    while (table.at(bucket))
                        bucket = (bucket + 1) & (size - 1);
                    table[bucket] = ++index;
                }
                stream << "static constexpr unsigned index_" << id << "[] = {";
                for (uint entry : std::as_const(table))
                    stream << entry << ',';
                stream << "};\n";
            }
            stream << "static constexpr QQmlPrivate::QmlUnitCacheEntry files_" << id++ << "[] = {\n";
            for (auto file = files.cbegin(); file != files.cend(); ++file) {
                stream << "    {u\"" << escape(file.key()) << "\", &QmlCacheGeneratedCode::"
                       << file.value() << "::unit},\n";
            }
            stream << "};\n";
        }
        if (!directories.isEmpty()) {
            stream << "Q_CONSTINIT static QQmlPrivate::RegisterQmlUnitCacheHook directories[] = {\n";
            id = 0;
            for (auto it = directories.cbegin(); it != directories.cend(); ++it) {
                const uint size = indexSize(it.value().size());
                stream << "    {" << (size ? 3 : 2) << ", " << qt_hash(it.key())
                       << "u, u\"" << escape(it.key()) << "\", files_" << id << ", "
                       << it.value().size();
                if (size)
                    stream << ", index_" << id << ", " << size - 1;
                stream << "},\n";
                ++id;
            }
            stream << "};\n"
                      "struct Registry {\n"
                      "    Registry() {\n"
                      "        for (auto &dir : directories)\n"
                      "            QQmlPrivate::qmlregister(QQmlPrivate::QmlUnitCacheHookRegistration, &dir);\n"
                      "    }\n"
                      "    ~Registry() {\n"
                      "        for (auto &dir : directories)\n"
                      "            QQmlPrivate::qmlunregister(QQmlPrivate::QmlUnitCacheHookRegistration, quintptr(&dir));\n"
                      "    }\n"
                      "};\n"
                      "Q_GLOBAL_STATIC(Registry, unitRegistry)\n";
        } else {
            stream << "static void unitRegistry() {}\n";
        }
        stream << "}\n";

        for (const QString &mapping: resourceFileMappings) {
            QString originalResourceFile = mapping;
            QString newResourceFile;
            const int mappingSplit = originalResourceFile.indexOf(QLatin1Char('='));
            if (mappingSplit != -1) {
                newResourceFile = originalResourceFile.mid(mappingSplit + 1);
                originalResourceFile.truncate(mappingSplit);
            }

            const QString suffix = qtResourceNameForFile(originalResourceFile);
            const QString initFunction = QLatin1String("qInitResources_") + suffix;

            stream << QStringLiteral("int QT_MANGLE_NAMESPACE(%1)() {\n").arg(initFunction);
            stream << "    ::unitRegistry();\n";
            if (!newResourceFile.isEmpty())
                stream << "    Q_INIT_RESOURCE(" << qtResourceNameForFile(newResourceFile) << ");\n";
            stream << "    return 1;\n";
            stream << "}\n";
            stream << "Q_CONSTRUCTOR_FUNCTION(QT_MANGLE_NAMESPACE(" << initFunction << "))\n";

            const QString cleanupFunction = QLatin1String("qCleanupResources_") + suffix;
            stream << QStringLiteral("int QT_MANGLE_NAMESPACE(%1)() {\n").arg(cleanupFunction);
            if (!newResourceFile.isEmpty())
                stream << "    Q_CLEANUP_RESOURCE(" << qtResourceNameForFile(newResourceFile) << ");\n";
            stream << "    return 1;\n";
            stream << "}\n";
        }
    }

#if QT_CONFIG(temporaryfile)
    QSaveFile f(outputFileName);
#else
    QFile f(outputFileName);
#endif
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        *errorString = f.errorString();
        return false;
    }

    if (f.write(generatedLoaderCode) != generatedLoaderCode.size()) {
        *errorString = f.errorString();
        return false;
    }

#if QT_CONFIG(temporaryfile)
    if (!f.commit()) {
        *errorString = f.errorString();
        return false;
    }
#endif

    return true;
}

QT_END_NAMESPACE
