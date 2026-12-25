// Yeria - Hebrew vowel signs: a row of them, each put on the letter beside the cursor (it is marked on the page while the row is
// open). A sign that is chosen again is taken away; the arrow keys go to the next letter. The signs that Windows types with
// the right Alt key work too, in every editor (see isNiqqudKey).
#pragma once

#include <QTextEdit>
#include <QWidget>

#include <functional>

class QKeyEvent;
class QMenu;

namespace yeria {

// A key that types a vowel sign: Windows says Ctrl+Alt of the right Alt key, and it must not be taken for a shortcut
bool isNiqqudKey(const QKeyEvent* e);
bool isNiqqud(QChar c);

// The letter that a sign would go to: before the cursor, or the first one of the line. `length`: with the signs that it has
bool niqqudLetter(const QTextCursor& at, int* position, int* length);
void putNiqqud(QTextCursor& at, char32_t sign);  // (0x05D5 with a sign after it in the row: a whole vav is written)
void removeNiqqud(QTextCursor& at);              // of the selected words, or of the letter

// ---- signs from the dictionary (core/Niqqud.h)
struct Pointed {
    int done = 0, unsure = 0, unknown = 0;
};
// The words that are selected, or all of them when `all`; what has signs already stays. One step that can be undone.
// A word with several readings gets the most frequent and a dotted line under it, until the person chooses
Pointed pointWords(const QTextCursor& at, bool all);
// The readings of the word at the cursor, at the top of a menu; false: there is nothing to choose
bool addReadings(QMenu* m, const QTextCursor& at);
bool nextUnsure(QTextCursor& at);  // the next word with a dotted line is selected
bool isUnsure(const QTextCharFormat& f);

class NiqqudBar : public QWidget {
    Q_OBJECT
public:
    struct Editor {  // (a QTextEdit or a QPlainTextEdit)
        std::function<QTextCursor()> cursor;
        std::function<void(const QTextCursor&)> setCursor;
        std::function<void(const QList<QTextEdit::ExtraSelection>&)> mark;
        std::function<QPoint()> below;                // the cursor, on the screen
        std::function<void(const QString&)> say;      // to the person
    };
    NiqqudBar(QWidget* parent, Editor editor, bool names);
    void follow();  // the cursor moved: another letter is marked

protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    void pointAll();
    void toNextUnsure();
    void learnWords();  // what the person pointed and the dictionary does not have
    Editor m_editor;
};

}  // namespace yeria
