// Yeria - e-books (EPUB).
//
//  * PDF -> EPUB 3 (with what older readers need too): chapters, contents, pictures, tables and footnotes, from the page
//    structure (core/Layout.h). The words flow, so that the letters can be as large as the reader wants.
//  * EPUB -> PDF: the book becomes a text of core/Compose.h, and is typeset from it. So it can also be written on.
#pragma once

#include <QList>
#include <QString>

namespace yeria {

class PdfDocument;

namespace epub {

// letters: how many letters the book has (a scan that was not recognized has none, only pictures)
bool fromPdf(PdfDocument& doc, const QString& outPath, QString* error = nullptr, const QList<int>& pages = {}, int* letters = nullptr);

// The book as a text of core/Compose.h; its pictures are put in `dir`. Empty: it cannot be read (`error` says why)
QString toSource(const QString& path, const QString& dir, QString* error = nullptr);
bool toPdf(const QString& path, const QString& outPdf, QString* error = nullptr);
QString toMarkdown(const QString& path, QString* error = nullptr);

}  // namespace epub
}  // namespace yeria
