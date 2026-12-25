// Yeria - font, size, bold, italic, underline and colours at the top of the menu of the right mouse button, where the words are.
#pragma once

#include <QColor>
#include <QString>

#include <functional>

class QAbstractItemModel;
class QMenu;

namespace yeria {

struct WordsLook {
    QString family;
    double size = 12;
    bool bold = false, italic = false, underline = false;
};
struct WordsActions {
    std::function<void(const QString&)> family;
    std::function<void(double)> size;
    std::function<void(bool)> bold, italic, underline;
    std::function<void(const QColor&)> ink;
};
// `fonts`: a list of names; it is not taken over
void addWordsBar(QMenu* m, const WordsLook& now, QAbstractItemModel* fonts, const WordsActions& run);

}  // namespace yeria
