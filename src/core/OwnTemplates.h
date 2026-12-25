// Yeria - the user's own beginnings of documents (a letter with the logo of the office ...). Each is a folder with
// its text (core/Compose.h), its name and its pictures.
#pragma once

#include <QString>
#include <QVector>

namespace yeria::owntemplates {

struct Own {
    QString dir, name;
};

// Of the folder `root`, by name
QVector<Own> all(const QString& root);
// A new one, or in the place of `over` (one of all()). The pictures that the text mentions are copied from `pictures`.
// Returns its folder; empty: it could not be written.
QString add(const QString& root, const QString& name, const QString& source, const QString& pictures, const QString& over = {});
bool rename(const Own& t, const QString& name);
bool remove(const QString& root, const Own& t);

// The text of a new document that begins from it, with the date of today; its pictures are copied to `dir` (when given)
QString begin(const Own& t, const QString& dir = {});

// A line that is nothing but a date ("25.12.2026", "Date: 25 December 2026") shows the day on which the document is written
QString datesTaken(const QString& source);
QString datesPut(const QString& source);

}  // namespace yeria::owntemplates
