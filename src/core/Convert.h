// Yeria - document conversion.
//
//  * PDF -> Word (.docx), Excel (.xlsx) and Markdown, from the page structure (core/Layout.h)
//  * Word / Excel / PowerPoint -> Markdown, read directly from the files (no Office needed),
//    in the spirit of Microsoft's MarkItDown
//  * Office files -> PDF through the installed Microsoft Office (or LibreOffice), so the
//    result looks exactly like the original; e-books by Yeria itself (core/Epub.h)
#pragma once

#include <QList>
#include <QString>
#include <QStringList>

namespace yeria {

class PdfDocument;

namespace convert {

// ---- from PDF
bool pdfToDocx(PdfDocument& doc, const QString& outPath, QString* error = nullptr, const QList<int>& pages = {});
// The tables of the PDF, one sheet each (a table that continues over pages stays on one sheet).
// Without tables, the text goes in one column. tableCount: tables found.
bool pdfToXlsx(PdfDocument& doc, const QString& outPath, QString* error = nullptr, const QList<int>& pages = {}, int* tableCount = nullptr);
// imageDir: when set, pictures are saved there and linked (relative to the Markdown file's folder `mdDir`)
QString pdfToMarkdown(PdfDocument& doc, const QList<int>& pages = {}, const QString& imageDir = {}, const QString& mdDir = {});

// ---- to Markdown (any supported file: pdf, docx, xlsx, pptx, epub, csv, txt, md)
QString toMarkdown(const QString& path, QString* error = nullptr, const QByteArray& pdfPassword = {});
QString docxToMarkdown(const QString& path, QString* error = nullptr);
QString xlsxToMarkdown(const QString& path, QString* error = nullptr);
QString pptxToMarkdown(const QString& path, QString* error = nullptr);
QStringList markdownInputSuffixes();  // without dots

// ---- Office, e-books -> PDF
enum class OfficeApp { None, Word, Excel, PowerPoint };
OfficeApp officeAppFor(const QString& path);  // by file type
QStringList officeSuffixes();                 // files that can become PDF (without dots)
bool officeAvailable(OfficeApp app);          // Microsoft Office or LibreOffice installed
// Blocks until done (up to `timeoutMs`). Never modifies the input file.
// ownReading: Office is not there or gave an empty page, and Yeria read the Word file itself: the words are all there, the look may differ
bool officeToPdf(const QString& in, const QString& outPdf, QString* error = nullptr, int timeoutMs = 180000, bool* ownReading = nullptr);

}  // namespace convert
}  // namespace yeria
