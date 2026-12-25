#include "ui/NiqqudBar.h"

#include "app/Icons.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QPainter>
#include <QTextBlock>
#include <QTextDocument>
#include <QToolButton>

namespace yeria {

namespace {

constexpr char16_t kDagesh = 0x05BC, kShin = 0x05C1, kSin = 0x05C2, kHolam = 0x05B9;
enum : char32_t { kShuruk = 0x10000 + kDagesh, kHolamVav = 0x10000 + kHolam };  // a vav of its own, with the sign in it

bool isLetter(QChar c) { return c.unicode() >= 0x05D0 && c.unicode() <= 0x05EA; }
bool isVowel(QChar c) { return (c.unicode() >= 0x05B0 && c.unicode() <= 0x05BB) || c.unicode() == 0x05C7; }

// one letter has one vowel, one point of a shin, and a dagesh; in the order that fonts expect
QString arranged(const QString& signs) {
    QString shin, dagesh, vowel, other;
    for (QChar c : signs) {
        if (c.unicode() == kShin || c.unicode() == kSin) shin = c;
        else if (c.unicode() == kDagesh) dagesh = c;
        else if (isVowel(c)) vowel = c;
        else other += c;
    }
    return shin + dagesh + vowel + other;
}

struct Sign {
    char32_t code;
    const char* shown;  // on a letter
    const char* name;
};
const Sign kSigns[] = {
    {0x05B8, "בָ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Kamatz")}, {0x05B7, "בַ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Patah")}, {0x05B6, "בֶ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Segol")},
    {0x05B5, "בֵ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Tzere")}, {0x05B4, "בִ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Hiriq")}, {kHolam, "בֹ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Holam")},
    {kHolamVav, "וֹ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Full holam")}, {kShuruk, "וּ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Shuruk")}, {0x05BB, "בֻ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Kubutz")},
    {0x05B0, "בְ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Sheva")}, {0x05B2, "חֲ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Hataf patah")}, {0x05B1, "אֱ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Hataf segol")},
    {0x05B3, "חֳ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Hataf kamatz")}, {kDagesh, "בּ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Dagesh")}, {kShin, "שׁ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Shin, right")},
    {kSin, "שׂ", QT_TRANSLATE_NOOP("yeria::NiqqudBar", "Sin, left")},
};

}  // namespace

bool isNiqqud(QChar c) { return c.unicode() >= 0x0591 && c.unicode() <= 0x05C7 && c.category() == QChar::Mark_NonSpacing; }

bool isNiqqudKey(const QKeyEvent* e) {
    const QString t = e->text();
    return !t.isEmpty() && isNiqqud(t[0]);
}

bool niqqudLetter(const QTextCursor& at, int* position, int* length) {
    const QTextBlock b = at.block();
    const QString t = b.text();
    int i = (at.hasSelection() ? at.selectionEnd() : at.position()) - b.position() - 1;
    if (at.hasSelection() && b.position() > at.selectionEnd()) return false;
    i = std::min(i, int(t.size()) - 1);
    while (i >= 0 && isNiqqud(t[i])) --i;
    // at the beginning of a word: its first letter
    if (i < 0 || !isLetter(t[i])) {
        ++i;
        while (i < t.size() && isNiqqud(t[i])) ++i;
        if (i >= t.size() || !isLetter(t[i])) return false;
    }
    int n = 1;
    while (i + n < t.size() && isNiqqud(t[i + n])) ++n;
    *position = b.position() + i;
    *length = n;
    return true;
}

void putNiqqud(QTextCursor& at, char32_t sign) {
    int from = 0, length = 0;
    const bool vav = sign >= 0x10000;
    const QChar mark(char16_t(sign & 0xFFFF));
    const bool found = niqqudLetter(at, &from, &length);
    QTextCursor c(at.document());
    if (vav) {
        const QChar letter = found ? at.document()->characterAt(from) : QChar();
        if (letter != QChar(0x05D5)) {  // a vav is written after the letter
            c = at;
            if (found) c.setPosition(from + length);
            QTextCharFormat f = c.charFormat();
            c.insertText(QString(QChar(0x05D5)) + mark, f);
            at = c;
            return;
        }
    }
    if (!found) return;
    c.setPosition(from + 1);
    c.setPosition(from + length, QTextCursor::KeepAnchor);
    QString signs = c.selectedText();
    if (signs.contains(mark)) signs.remove(mark);
    else signs += mark;
    // (what is before a sign is the letter: the look is taken from it)
    QTextCursor letter(at.document());
    letter.setPosition(from + 1);
    c.insertText(arranged(signs), letter.charFormat());
    at.setPosition(c.position());
}

void removeNiqqud(QTextCursor& at) {
    int from = 0, length = 0;
    if (at.hasSelection()) from = at.selectionStart(), length = at.selectionEnd() - from;
    else if (!niqqudLetter(at, &from, &length)) return;
    QTextCursor c(at.document());
    c.beginEditBlock();
    int left = length;
    for (int i = from + length - 1; i >= from; --i)
        if (isNiqqud(at.document()->characterAt(i))) {
            c.setPosition(i);
            c.deleteChar();
            --left;
        }
    c.endEditBlock();
    const bool some = at.hasSelection();
    at.setPosition(from);
    at.setPosition(from + left, some ? QTextCursor::KeepAnchor : QTextCursor::MoveAnchor);
}

NiqqudBar::NiqqudBar(QWidget* parent, Editor editor, bool names) : QWidget(parent), m_editor(std::move(editor)) {
    setAccessibleName(tr("Vowel signs"));
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(2, 0, 2, 0);
    lay->setSpacing(1);
    const qreal dpr = devicePixelRatioF();
    auto button = [&](const QIcon& icon, const QString& name, const std::function<void(QTextCursor&)>& run) {
        auto* b = new QToolButton(this);
        b->setIcon(icon);
        b->setIconSize({30, 32});
        b->setText(name);
        b->setToolTip(name);
        b->setAccessibleName(name);
        b->setAutoRaise(true);
        b->setFocusPolicy(Qt::TabFocus);  // (a click leaves the cursor in the text)
        b->setToolButtonStyle(names ? Qt::ToolButtonTextUnderIcon : Qt::ToolButtonIconOnly);
        connect(b, &QToolButton::clicked, this, [this, run] {
            QTextCursor c = m_editor.cursor();
            run(c);
            m_editor.setCursor(c);
            follow();
        });
        lay->addWidget(b);
    };
    QFont f(QStringList{QStringLiteral("David"), QStringLiteral("Times New Roman"), QStringLiteral("Arial")});
    f.setPixelSize(25);
    for (const Sign& s : kSigns) {
        QPixmap p(QSize(30, 32) * dpr);
        p.setDevicePixelRatio(dpr);
        p.fill(Qt::transparent);
        QPainter pt(&p);
        pt.setFont(f);
        pt.setPen(palette().color(QPalette::ButtonText));
        pt.drawText(QRectF(0, -2, 30, 32), Qt::AlignCenter, QString::fromUtf8(s.shown));
        pt.end();
        button(QIcon(p), tr(s.name), [code = s.code](QTextCursor& c) { putNiqqud(c, code); });
    }
    button(Icons::get(QStringLiteral("eraser")), tr("Without signs"), [](QTextCursor& c) { removeNiqqud(c); });
}

void NiqqudBar::follow() {
    if (!isVisible()) return;
    QList<QTextEdit::ExtraSelection> marks;
    int from = 0, length = 0;
    const QTextCursor now = m_editor.cursor();
    if (!now.hasSelection() && niqqudLetter(now, &from, &length)) {
        QTextEdit::ExtraSelection m;
        m.cursor = QTextCursor(now.document());
        m.cursor.setPosition(from);
        m.cursor.setPosition(from + length, QTextCursor::KeepAnchor);
        m.format.setBackground(QColor(255, 224, 130));
        marks << m;
    }
    m_editor.mark(marks);
}

void NiqqudBar::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    follow();
}
void NiqqudBar::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    m_editor.mark({});
}

}  // namespace yeria
