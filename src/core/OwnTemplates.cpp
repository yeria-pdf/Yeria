#include "core/OwnTemplates.h"

#include "core/Compose.h"

#include <QCollator>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>

namespace yeria::owntemplates {

namespace {

constexpr char kText[] = "text.txt", kName[] = "name.txt";

QString path(const QString& dir, const char* file) { return dir + QLatin1Char('/') + QLatin1String(file); }

QString read(const QString& file) {
    QFile f(file);
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : QString();
}

bool write(const QString& file, const QString& text) {
    QSaveFile f(file);
    const QByteArray data = text.toUtf8();
    return f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit();
}

QFileInfoList pictures(const QString& dir) {
    static const QStringList kinds{QStringLiteral("*.png"), QStringLiteral("*.jpg"), QStringLiteral("*.jpeg"), QStringLiteral("*.bmp"), QStringLiteral("*.gif"),
                                   QStringLiteral("*.webp"), QStringLiteral("*.tif"), QStringLiteral("*.tiff"), QStringLiteral("*.svg")};
    return dir.isEmpty() ? QFileInfoList() : QDir(dir).entryInfoList(kinds, QDir::Files);
}

QString months(QLocale::Language l) {
    QStringList out;
    for (int m = 1; m <= 12; ++m) out << QRegularExpression::escape(QLocale(l).monthName(m, QLocale::LongFormat));
    return out.join('|');
}

}  // namespace

QVector<Own> all(const QString& root) {
    QVector<Own> out;
    for (const QFileInfo& f : QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString name = read(path(f.absoluteFilePath(), kName)).trimmed();
        if (!name.isEmpty() && QFile::exists(path(f.absoluteFilePath(), kText))) out << Own{f.absoluteFilePath(), name};
    }
    QCollator by;
    by.setNumericMode(true);
    std::sort(out.begin(), out.end(), [&](const Own& a, const Own& b) { return by.compare(a.name, b.name) < 0; });
    return out;
}

QString add(const QString& root, const QString& name, const QString& source, const QString& from, const QString& over) {
    if (name.trimmed().isEmpty() || source.trimmed().isEmpty()) return {};
    // written whole beside the old one, which goes away only then
    const QString dir = root + QLatin1Char('/') + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!QDir().mkpath(dir)) return {};
    bool ok = true;
    for (const QFileInfo& p : pictures(from))
        if (source.contains(p.fileName())) ok = ok && QFile::copy(p.absoluteFilePath(), dir + QLatin1Char('/') + p.fileName());
    compose::Parts parts = compose::split(datesTaken(source));
    parts.set(QStringLiteral("title"), name.simplified());
    ok = ok && write(path(dir, kText), compose::join(parts)) && write(path(dir, kName), name.simplified());
    if (!ok) {
        QDir(dir).removeRecursively();
        return {};
    }
    if (!over.isEmpty()) remove(root, {over, {}});
    return dir;
}

bool rename(const Own& t, const QString& name) {
    if (name.trimmed().isEmpty()) return false;
    compose::Parts parts = compose::split(read(path(t.dir, kText)));
    parts.set(QStringLiteral("title"), name.simplified());
    return write(path(t.dir, kText), compose::join(parts)) && write(path(t.dir, kName), name.simplified());
}

bool remove(const QString& root, const Own& t) {
    // (only a folder of ours)
    if (root.isEmpty() || QFileInfo(t.dir).absolutePath() != QFileInfo(root).absoluteFilePath() || !QFile::exists(path(t.dir, kText))) return false;
    return QDir(t.dir).removeRecursively();
}

QString begin(const Own& t, const QString& dir) {
    if (!dir.isEmpty())
        for (const QFileInfo& p : pictures(t.dir)) QFile::copy(p.absoluteFilePath(), dir + QLatin1Char('/') + p.fileName());
    return datesPut(read(path(t.dir, kText)));
}

QString datesTaken(const QString& source) {
    // what may stand around the date: signs of bold and the like, a colour, the word "date"
    static const QString around = QStringLiteral("(?:\\*\\*|__|\\*|\\{[^{}\\n]*\\})*"), word = QStringLiteral("(?:(?:תאריך|Date|Дата)\\s*:?\\s*)?");
    static const QRegularExpression hebrew(QStringLiteral("^(%1%2%1)\\d{1,2} ב?(?:%3) \\d{4}(%1\\\\?)$").arg(around, word, months(QLocale::Hebrew)), QRegularExpression::MultilineOption);
    static const QRegularExpression english(QStringLiteral("^(%1%2%1)\\d{1,2} (?:%3) \\d{4}(%1\\\\?)$").arg(around, word, months(QLocale::English)), QRegularExpression::MultilineOption);
    static const QRegularExpression numbers(QStringLiteral("^(%1%2%1)\\d{1,2}([./-])\\d{1,2}\\2\\d{4}(%1\\\\?)$").arg(around, word), QRegularExpression::MultilineOption);
    QString s = source;
    s.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    s.replace(hebrew, QStringLiteral("\\1%TODAY-HE%\\2"));
    s.replace(english, QStringLiteral("\\1%TODAY-EN%\\2"));
    s.replace(numbers, QStringLiteral("\\1%TODAY\\2%\\3"));
    return s;
}

QString datesPut(const QString& source) {
    const QDate d = QDate::currentDate();
    QString s = source;
    s.replace(QLatin1String("%TODAY-HE%"), QLocale(QLocale::Hebrew).toString(d, QStringLiteral("d 'ב'MMMM yyyy")));
    s.replace(QLatin1String("%TODAY-EN%"), QLocale(QLocale::English).toString(d, QStringLiteral("d MMMM yyyy")));
    for (const QString& sep : {QStringLiteral("."), QStringLiteral("/"), QStringLiteral("-")})
        s.replace(QStringLiteral("%TODAY") + sep + QLatin1Char('%'), QString::number(d.day()) + sep + QString::number(d.month()) + sep + QString::number(d.year()));
    return s;
}

}  // namespace yeria::owntemplates
