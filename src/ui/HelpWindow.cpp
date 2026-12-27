#include "ui/HelpWindow.h"

#include "app/Icons.h"
#include "app/Settings.h"
#include "app/Shortcuts.h"

#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QSplitter>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QUrl>
#include <QVBoxLayout>

namespace yeria {

static QString plainName(QString s) {
    s.remove('&');
    while (s.endsWith('.') || s.endsWith(QChar(0x2026))) s.chop(1);
    return s;
}

static QString keysText(const QKeySequence& k) { return Shortcuts::shown(k); }

// While writing a document (ui/WriterWindow; they are not of the menus and cannot be changed)
static const std::pair<const char*, const char*> kWriter[] = {
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "How it will be printed"), "Ctrl+Alt+P"}, {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Open as PDF"), "Ctrl+P"},
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Bold"), "Ctrl+B"}, {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Italic"), "Ctrl+I"},
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Underline"), "Ctrl+U"}, {QT_TRANSLATE_NOOP("yeria::WriterWindow", "As the words around it"), "Ctrl+Space"},
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "To the right"), "Ctrl+R"}, {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Centred"), "Ctrl+E"},
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "To the left"), "Ctrl+L"}, {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Justified"), "Ctrl+J"},
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "List"), "Ctrl+Shift+L"}, {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Footnote..."), "Ctrl+Alt+F"},
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Link..."), "Ctrl+K"}, {QT_TRANSLATE_NOOP("yeria::WriterWindow", "New page"), "Ctrl+Return"},
    {QT_TRANSLATE_NOOP("yeria::WriterWindow", "Check"), "F7"}};

QString HelpWindow::guide(const QString& language, QStringList* unknown) {
    QFile f(QStringLiteral(":/help/%1.md").arg(language));
    if (!f.exists()) f.setFileName(QStringLiteral(":/help/en.md"));
    if (!f.open(QIODevice::ReadOnly)) return {};
    QString s = QString::fromUtf8(f.readAll());
    s.remove('\r');
    const auto& entries = Shortcuts::instance().entries();
    const auto keys = Shortcuts::instance().keys();
    QString all;
    for (const Shortcuts::Entry& e : entries)
        if (const QKeySequence k = keys.value(e.id); !k.isEmpty()) all += QStringLiteral("- **%1:** %2\n").arg(plainName(e.name), keysText(k));
    s.replace(QStringLiteral("{all-keys}"), all.trimmed());
    QString writer;
    for (const auto& [name, k] : kWriter) writer += QStringLiteral("- **%1:** %2\n").arg(plainName(QCoreApplication::translate("yeria::WriterWindow", name)), keysText(QKeySequence::fromString(QLatin1String(k))));
    s.replace(QStringLiteral("{writer-keys}"), writer.trimmed());
    static const QRegularExpression command(QStringLiteral("\\{([a-zA-Z]+\\.[a-zA-Z]+)\\}"));
    for (auto m = command.match(s); m.hasMatch(); m = command.match(s, m.capturedStart())) {
        QString said;
        for (const Shortcuts::Entry& e : entries) {
            if (e.id != m.captured(1)) continue;
            said = plainName(e.group) + QStringLiteral(" > ") + plainName(e.name);
            if (const QKeySequence k = keys.value(e.id); !k.isEmpty()) said += QStringLiteral(" (") + keysText(k) + ')';
            break;
        }
        if (said.isEmpty() && unknown) *unknown << m.captured(1);
        s.replace(m.capturedStart(), m.capturedLength(), said.isEmpty() ? QStringLiteral("?") : said);
    }
    return s;
}

void HelpWindow::open(QWidget* parent) {
    static QPointer<HelpWindow> one;
    if (!one) {
        one = new HelpWindow(parent);
        one->setAttribute(Qt::WA_DeleteOnClose);
    }
    one->QDialog::show();
    one->raise();
    one->activateWindow();
}

HelpWindow::HelpWindow(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Guide"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    const QStringList parts = guide(Settings::instance().language()).split(QStringLiteral("\n## "));
    for (int i = 1; i < parts.size(); ++i) m_subjects.push_back({parts[i].section('\n', 0, 0).trimmed(), parts[i].section('\n', 1).trimmed()});

    auto* lay = new QVBoxLayout(this);
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search the guide: sign, scan, password..."));
    m_search->setAccessibleName(tr("Search the guide"));
    m_search->setClearButtonEnabled(true);
    m_search->setMinimumHeight(36);
    lay->addWidget(m_search);
    auto* split = new QSplitter(this);
    m_list = new QListWidget(split);
    m_list->setAccessibleName(tr("Subjects"));
    m_list->setWordWrap(true);
    m_list->setSpacing(3);
    m_text = new QTextBrowser(split);
    m_text->setAccessibleName(tr("The guide"));
    m_text->setOpenLinks(false);
    m_text->document()->setDocumentMargin(18);
    QFont large = m_text->font();
    large.setPointSizeF(large.pointSizeF() * 1.2);
    m_text->setFont(large);
    QFont names = m_list->font();
    names.setPointSizeF(names.pointSizeF() * 1.1);
    m_list->setFont(names);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setChildrenCollapsible(false);
    lay->addWidget(split, 1);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Close, this);
    lay->addWidget(box);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    for (QAbstractButton* b : box->buttons())
        if (auto* p = qobject_cast<QPushButton*>(b)) p->setAutoDefault(false);
    connect(m_text, &QTextBrowser::anchorClicked, this, [](const QUrl& u) {
        if (u.scheme() == QLatin1String("https")) QDesktopServices::openUrl(u);
    });
    connect(m_list, &QListWidget::currentRowChanged, this, &HelpWindow::show);
    connect(m_search, &QLineEdit::textChanged, this, &HelpWindow::find);
    connect(m_search, &QLineEdit::returnPressed, this, [this] { m_text->setFocus(); });
    for (const Subject& s : std::as_const(m_subjects)) m_list->addItem(s.title);
    resize(960, 680);
    split->setSizes({270, 690});
    m_list->setCurrentRow(0);
    m_search->setFocus();
}

void HelpWindow::show(int row) {
    if (row < 0 || row >= m_subjects.size()) return m_text->clear();
    m_text->setMarkdown(QStringLiteral("## ") + m_subjects[row].title + QStringLiteral("\n\n") + m_subjects[row].text);
    // (every paragraph in the direction of the program: one that begins with a word in English too)
    QTextCursor c(m_text->document());
    c.select(QTextCursor::Document);
    QTextBlockFormat f;
    f.setLayoutDirection(layoutDirection());
    c.mergeBlockFormat(f);
    for (QTextBlock b = m_text->document()->begin(); b.isValid(); b = b.next()) {
        QTextCursor at(b);
        QTextBlockFormat own = b.blockFormat();
        own.setTopMargin(own.headingLevel() > 0 ? 14 : 4);
        own.setBottomMargin(6);
        own.setLineHeight(125, QTextBlockFormat::ProportionalHeight);
        at.setBlockFormat(own);
    }
    const QString words = m_search->text().trimmed();
    QList<QTextEdit::ExtraSelection> found;
    if (words.size() > 1) {
        QTextCharFormat mark;
        mark.setBackground(QColor("#ffe27a"));
        mark.setForeground(Qt::black);
        for (QTextCursor at = m_text->document()->find(words); !at.isNull(); at = m_text->document()->find(words, at)) found.push_back({at, mark});
    }
    m_text->setExtraSelections(found);
    m_text->moveCursor(QTextCursor::Start);
    if (!found.isEmpty()) {
        m_text->setTextCursor(found.first().cursor);
        QTextCursor none = m_text->textCursor();
        none.clearSelection();
        m_text->setTextCursor(none);
        m_text->ensureCursorVisible();
    }
}

void HelpWindow::find(const QString& words) {
    const QStringList all = words.simplified().split(' ', Qt::SkipEmptyParts);
    int first = -1;
    for (int i = 0; i < m_subjects.size(); ++i) {
        const QString in = m_subjects[i].title + ' ' + m_subjects[i].text;
        const bool has = std::all_of(all.begin(), all.end(), [&](const QString& w) { return in.contains(w, Qt::CaseInsensitive); });
        m_list->item(i)->setHidden(!has);
        // (a subject that is named so comes before one that only speaks of it)
        if (has && (first < 0 || (!all.isEmpty() && m_subjects[i].title.contains(all.first(), Qt::CaseInsensitive) && !m_subjects[first].title.contains(all.first(), Qt::CaseInsensitive)))) first = i;
    }
    if (first < 0) {
        m_list->setCurrentRow(-1);
        m_text->setPlainText(tr("Nothing was found. Try another word, or fewer letters of it."));
        return;
    }
    if (m_list->currentRow() == first) show(first);
    else m_list->setCurrentRow(first);
}

}  // namespace yeria
