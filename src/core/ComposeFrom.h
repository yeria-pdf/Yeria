// Yeria - the pages of a PDF that was made elsewhere (a letter from Word ...) turned into a text that can be written on
// (core/Compose.h), as near to how they look as can be: paper, margins, font, sizes, colours, sides, pictures, tables,
// and the line at the foot. For templates of the user's own.
#pragma once

#include <QString>

namespace yeria {

class PdfDocument;

namespace compose {

// Pictures are saved in `dir`. Empty: there is nothing on the pages that can be read.
QString fromPages(PdfDocument& doc, const QString& dir);

}  // namespace compose
}  // namespace yeria
