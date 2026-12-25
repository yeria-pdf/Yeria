// Yeria - Hebrew vowel signs: a row of them, each put on the letter beside the cursor (it is marked on the page while the row is
// open). A sign that is chosen again is taken away; the arrow keys go to the next letter. The signs that Windows types with
// the right Alt key work too, in every editor (see isNiqqudKey).
#pragma once

#include <QTextEdit>
#include <QWidget>

#include <functional>

class QKeyEvent;

namespace yeria {

// A key that types a vowel sign: Windows says Ctrl+Alt of the right Alt key, and it must not be taken for a shortcut
bool isNiqqudKey(const QKeyEvent* e);
bool isNiqqud(QChar c);

// The letter that a sign would go to: before the cursor, or the first one of the line. `length`: with the signs that it has
bool niqqudLetter(const QTextCursor& at, int* position, int* length);
void putNiqqud(QTextCursor& at, char32_t sign);  // (0x05D5 with a sign after it in the row: a whole vav is written)
void removeNiqqud(QTextCursor& at);              // of the selected words, or of the letter

class NiqqudBar : public QWidget {
    Q_OBJECT
public:
    struct Editor {  // (a QTextEdit or a QPlainTextEdit)
        std::function<QTextCursor()> cursor;
        std::function<void(const QTextCursor&)> setCursor;
        std::function<void(const QList<QTextEdit::ExtraSelection>&)> mark;
    };
    NiqqudBar(QWidget* parent, Editor editor, bool names);
    void follow();  // the cursor moved: another letter is marked

protected:
    void showEvent(QShowEvent* e) override;
    void hideEvent(QHideEvent* e) override;

private:
    Editor m_editor;
};

}  // namespace yeria
