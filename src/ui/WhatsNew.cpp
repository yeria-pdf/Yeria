#include "ui/WhatsNew.h"

#include "app/Icons.h"
#include "app/Settings.h"

#include <QTemporaryDir>
#include <QProgressBar>
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QNetworkAccessManager>
#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QTextBrowser>
#include <QVBoxLayout>
#include <QVersionNumber>

namespace yeria {

namespace {
struct Item {
    QString icon, title, text;
};
struct Version {
    QString number;
    QList<Item> items;
};
}  // namespace

// The newest first. In plain words: what a person can do now, and where it is.
static QList<Version> releases() {
    return {
        {QStringLiteral("0.2.9"),
         {
             {"printer", WhatsNewDialog::tr("Printing only the pages you want"),
              WhatsNewDialog::tr("A new print window: all the pages, only the page that is open, or the numbers that you write. It says how many pages will be printed, and shows them.")},
         }},
        {QStringLiteral("0.2.8"),
         {
             {"file-import", WhatsNewDialog::tr("Word files open without Word"),
              WhatsNewDialog::tr("When Word is not on the computer, or gives back an empty page, Yeria reads the .docx file by itself: text, tables, pictures and footnotes. The pages may look a little different.")},
         }},
        {QStringLiteral("0.2.6"),
         {
             {"lock", WhatsNewDialog::tr("Your privacy, said clearly"),
              WhatsNewDialog::tr("Yeria looks for new versions only if you agree, and says when text may leave the computer: when you connect an AI program such as Claude.")},
             {"signature", WhatsNewDialog::tr("Clearer words about signatures"),
              WhatsNewDialog::tr("\"Lock the document against changes\" says what it does, and a timestamp says that it comes from an outside server.")},
         }},
        {QStringLiteral("0.2.5"),
         {
             {"book", WhatsNewDialog::tr("E-books (EPUB)"),
              WhatsNewDialog::tr("Convert > PDF to an e-book makes a book for a phone or an e-reader, with chapters, contents and footnotes. An e-book opens in Yeria like any file, becomes a PDF, and can go on to Word.")},
             {"file-text", WhatsNewDialog::tr("Better Hebrew and English together"),
              WhatsNewDialog::tr("Bold English words inside a Hebrew line stay in their order, and the number of a footnote stays beside its word when a PDF is converted.")},
         }},
        {QStringLiteral("0.2.4"),
         {
             {"help", WhatsNewDialog::tr("A guide"),
              WhatsNewDialog::tr("How to do things in Yeria, all the keyboard shortcuts, and questions and answers: F1, Help > Guide, or the button on the opening screen. With a search.")},
             {"alert-triangle", WhatsNewDialog::tr("Reports go to the right place"),
              WhatsNewDialog::tr("Help > Report a problem can open the form on the project's page, already filled in.")},
         }},
        {QStringLiteral("0.2.3"),
         {
             {"download", WhatsNewDialog::tr("Updating with one click"),
              WhatsNewDialog::tr("When a new version comes out, press \"Update now\": Yeria downloads it, installs it and opens again. No browser, and no blue window of Windows.")},
         }},
        {QStringLiteral("0.2.2"),
         {
             {"download", WhatsNewDialog::tr("Updating, step by step"),
              WhatsNewDialog::tr("When a new version comes out, Yeria also says what to do if Windows shows a blue window while it is being installed.")},
         }},
        {QStringLiteral("0.2.1"),
         {
             {"link", WhatsNewDialog::tr("Yeria has a site"),
              WhatsNewDialog::tr("With the download and a short explanation, to send to whoever needs it: Help > About Yeria > Yeria on the internet.")},
         }},
        {QStringLiteral("0.2.0"),
         {
             {"pencil", WhatsNewDialog::tr("Write a document in Yeria"),
              WhatsNewDialog::tr("A letter, a report, a form or a book, from the first word, written on the page itself as in a word processor. With tables, footnotes, "
                                 "formulas and signs. Each document is a tab, beside the home page and the open PDF files.")},
             {"copy", WhatsNewDialog::tr("Templates of your own"),
              WhatsNewDialog::tr("The letter paper of your office, from Word or a PDF, with its logo: Write a document > Add a template. Or press \"Save as a template\" while writing.")},
             {"columns", WhatsNewDialog::tr("Pages of Gemara"),
              WhatsNewDialog::tr("Write one: Rashi and Tosafot are arranged around the text by themselves, with Ein Mishpat and Mesoret HaShas in the margins (Write a document > Page of Gemara). "
                                 "A page of a PDF, also a scanned one in the letters of Rashi, is read with each text whole, and keeps its shape in Word.")},
             {"wand", WhatsNewDialog::tr("Hebrew vowel signs"),
              WhatsNewDialog::tr("While writing a document or editing a PDF, a row of signs for the letter at the cursor, and signs for all the words at once, from a dictionary that is on your computer. "
                                 "Where a word has several readings, the right button gives them.")},
             {"circle-check", WhatsNewDialog::tr("Check before sending"),
              WhatsNewDialog::tr("Words under a black box that can still be copied, comments that were left, empty fields, your name in the file: File > Check before "
                                 "sending shows them, and mends them with one click.")},
             {"message", WhatsNewDialog::tr("Corrections go back into the text"),
              WhatsNewDialog::tr("Somebody marked corrections on a PDF that you wrote in Yeria? Open it, choose \"Go on writing it\", and accept them one by one.")},
             {"id-badge", WhatsNewDialog::tr("Forms that know you"),
              WhatsNewDialog::tr("Write your name, ID number, address and phone once, and Yeria puts them into the right fields of every form. For several people too: "
                                 "Forms > Fill in my details.")},
             {"file-word", WhatsNewDialog::tr("Yeria inside Word"),
              WhatsNewDialog::tr("A \"Yeria\" tab in Word: open the document as a PDF, sign it, or save it. To add it: the \"Add to Word\" button at the top "
                    "of the window, or Tools > Install the Word add-in.")},
             {"file-text", WhatsNewDialog::tr("PDF to Word looks like the original"),
              WhatsNewDialog::tr("Drawings, circuits and formulas stay whole, lists keep their own numbers and letters, and headers, "
                                 "page numbers, bold and underlined words come along.")},
             {"folder-open", WhatsNewDialog::tr("Word and Excel files open right away"),
              WhatsNewDialog::tr("\"Open\" now shows Word, Excel and PowerPoint files and pictures too, not only PDF files.")},
             {"keyboard", WhatsNewDialog::tr("Keyboard shortcuts of your own"), WhatsNewDialog::tr("Choose the keys that are comfortable for you: Edit > Keyboard shortcuts.")},
             {"file-pencil", WhatsNewDialog::tr("Editing touches only what you change"),
              WhatsNewDialog::tr("Changing a word leaves the drawings, tables and formulas beside it exactly as they were. Typing in forms is kept, "
                                 "and Hebrew words with brackets, numbers and quotes are found.")},
             {"file-search", WhatsNewDialog::tr("Signs are read as they look"),
              WhatsNewDialog::tr("Ohm, degrees, arrows, check marks, Greek letters and mathematical signs stay right when you copy, search, edit or turn a PDF into Word.")},
             {"book", WhatsNewDialog::tr("Books open like books"),
              WhatsNewDialog::tr("Two pages side by side, bound on the right for Hebrew and on the left for foreign books, with the cover alone: "
                                 "View > Book, or the F8 key. A button on the side panel hides it.")},
             {"proofread", WhatsNewDialog::tr("Proof-reading"),
              WhatsNewDialog::tr("Replace, insert and delete words, and write comments that a typesetter sees in Acrobat too: the Proof-reading button, or F7. "
                                 "The comments can be sorted, filtered and ticked off.")},
             {"arrows-maximize", WhatsNewDialog::tr("A whole page at a time"),
              WhatsNewDialog::tr("Fit page (now Ctrl+0) fills the window from edge to edge, and the mouse wheel turns whole pages. Ctrl+1 is the actual size.")},
             {"palette", WhatsNewDialog::tr("Themes"), WhatsNewDialog::tr("Classic, office, notebook, wooden desk and more, each light, dark or soft: View > Theme.")},
             {"download", WhatsNewDialog::tr("Yeria tells you about updates"),
              WhatsNewDialog::tr("When a new version comes out, a button appears at the top of the window. Nothing is installed without you.")},
         }},
    };
}

static QPixmap roundIcon(const QString& name, const QColor& color, int d, qreal dpr) {
    QPixmap pm(QSize(d, d) * dpr);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(QRectF(0, 0, d, d));
    const int i = d * 11 / 20;
    p.drawPixmap(QPointF((d - i) / 2.0, (d - i) / 2.0), Icons::colored(name, Qt::white).pixmap(QSize(i, i), dpr));
    return pm;
}

static QLabel* text(const QString& words, double size, bool bold, QWidget* parent) {
    auto* l = new QLabel(words, parent);
    l->setTextFormat(Qt::PlainText);
    l->setWordWrap(true);
    // (as rich text: in plain right-to-left text Qt leaves the space at the end of a line inside it, and cuts a letter)
    l->setText(QStringLiteral("<p dir=\"%1\">%2</p>").arg(l->isRightToLeft() ? QStringLiteral("rtl") : QStringLiteral("ltr"), l->text().toHtmlEscaped()));
    l->setTextFormat(Qt::RichText);
    QFont f = l->font();
    f.setPointSizeF(f.pointSizeF() * size);
    f.setBold(bold);
    l->setFont(f);
    return l;
}

WhatsNewDialog::WhatsNewDialog(const QString& since, bool all, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("What's new in Yeria"));
    auto* lay = new QVBoxLayout(this);
    auto* head = new QHBoxLayout;
    auto* logo = new QLabel(this);
    logo->setPixmap(Icons::appIcon().pixmap(48, 48));
    head->addWidget(logo);
    head->addWidget(text(tr("What's new in Yeria"), 1.6, true, this), 1);
    lay->addLayout(head);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setAccessibleName(windowTitle());
    auto* page = new QWidget(scroll);
    auto* grid = new QGridLayout(page);
    grid->setColumnStretch(1, 1);
    grid->setHorizontalSpacing(14);
    grid->setVerticalSpacing(4);
    static const QList<QColor> colors{QColor("#2a5bd7"), QColor("#1d7a46"), QColor("#7b3fb8"), QColor("#b9400c"), QColor("#0f6e66")};
    int row = 0, n = 0;
    const QVersionNumber from = QVersionNumber::fromString(since);
    for (const Version& v : releases()) {
        if (!all && n > 0 && (from.isNull() || QVersionNumber::fromString(v.number) <= from)) break;
        grid->addWidget(text(tr("Version %1").arg(v.number), 1.1, true, page), row++, 0, 1, 2);
        for (const Item& it : v.items) {
            auto* icon = new QLabel(page);
            icon->setPixmap(roundIcon(it.icon, colors[n++ % colors.size()], 44, devicePixelRatioF()));
            grid->setRowMinimumHeight(row++, 8);
            grid->addWidget(icon, row, 0, 2, 1, Qt::AlignTop);
            grid->addWidget(text(it.title, 1.2, true, page), row++, 1);
            grid->addWidget(text(it.text, 1.1, false, page), row++, 1);
        }
        grid->setRowMinimumHeight(row++, 14);
    }
    grid->setRowStretch(row, 1);
    scroll->setWidget(page);
    lay->addWidget(scroll, 1);

    auto* bb = new QDialogButtonBox(this);
    QPushButton* ok = bb->addButton(tr("Got it"), QDialogButtonBox::AcceptRole);
    ok->setMinimumSize(140, 36);
    ok->setDefault(true);
    connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
    lay->addWidget(bb);
    resize(580, 600);
    ok->setFocus();
}

void WhatsNewDialog::showOnce(QWidget* parent, bool oldUser) {
    auto& s = Settings::instance().raw();
    const QString now = QStringLiteral(YERIA_VERSION);
    QString seen = s.value("ui/whatsNewSeen").toString();
    if (seen == now) return;
    if (seen.isEmpty() && oldUser) seen = QStringLiteral("0.1.0");  // (before Yeria kept this)
    s.setValue("ui/whatsNewSeen", now);
    // a small fix without news, or an older version put back, does not open a window
    if (!seen.isEmpty() && QVersionNumber::fromString(releases().first().number) <= QVersionNumber::fromString(seen)) return;
    WhatsNewDialog(seen, false, parent).exec();
}

// The notes come from the network: shown as words only, never given to a Markdown or HTML reader.
static QString plainNotes(QString s) {
    s.remove('\r');
    s.remove(QRegularExpression(QStringLiteral("<[^>\n]*>")));
    s.replace(QRegularExpression(QStringLiteral("^#+\\s*"), QRegularExpression::MultilineOption), QString());
    s.replace(QRegularExpression(QStringLiteral("^\\s*[-*]\\s+(?=\\S)"), QRegularExpression::MultilineOption), QStringLiteral("\u2022 "));
    s.replace(QRegularExpression(QStringLiteral("^\\s*[-*]\\s*$"), QRegularExpression::MultilineOption), QString());
    s.remove(QStringLiteral("**")).remove('`');
    return s.trimmed();
}

static void openDownload(QWidget* parent, const Updater::Release& r) {
    if (!QDesktopServices::openUrl(r.link))
        QMessageBox::warning(parent, WhatsNewDialog::tr("A new version of Yeria"), WhatsNewDialog::tr("The browser did not open. The address of the download:\n%1").arg(r.link.toString()));
}

QString showUpdate(QWidget* parent, const Updater::Release& r) {
    // (a copy that was unpacked by hand, or a file whose sum is not known: the browser downloads it, and the person opens it)
    const bool here = Updater::installed() && !r.sha256.isEmpty() && r.link.path().endsWith(QLatin1String("setup.exe"), Qt::CaseInsensitive);
    QDialog d(parent);
    d.setWindowTitle(WhatsNewDialog::tr("A new version of Yeria"));
    auto* lay = new QVBoxLayout(&d);
    lay->addWidget(text(WhatsNewDialog::tr("Yeria %1 is out").arg(r.version), 1.5, true, &d));
    lay->addWidget(text(WhatsNewDialog::tr("You have version %1. Your settings and documents stay as they are.").arg(QStringLiteral(YERIA_VERSION)), 1.1, false, &d));
    if (!r.notes.trimmed().isEmpty()) {
        auto* notes = new QTextBrowser(&d);
        notes->setAccessibleName(WhatsNewDialog::tr("What is new in it"));
        notes->setOpenLinks(false);
        QString words = r.notes;
        // (how to install by hand is written after what is new: docs/release-notes.md)
        if (const qsizetype at = words.indexOf(QStringLiteral("**איך מתקינים**")); here && at > 0) words.truncate(at);
        notes->setPlainText(plainNotes(words));
        lay->addWidget(notes, 1);
    }
    if (here) {
        lay->addWidget(text(WhatsNewDialog::tr("Yeria downloads the update, closes, and opens again in the new version. If a document was not saved, it asks first."), 1.0, false, &d));
    } else {
        lay->addWidget(text(WhatsNewDialog::tr("The download opens in your browser. When it ends, close Yeria and open the file that was downloaded."), 1.0, false, &d));
        lay->addWidget(text(WhatsNewDialog::tr("If Windows shows a blue window: \"More info\", and then \"Run anyway\". (Yeria has no digital signature yet.)"), 1.0, false, &d));
    }
    auto* bar = new QProgressBar(&d);
    bar->setAccessibleName(WhatsNewDialog::tr("Downloading the update"));
    bar->setRange(0, 0);
    bar->hide();
    lay->addWidget(bar);
    auto* row = new QHBoxLayout;
    auto* skip = new QPushButton(WhatsNewDialog::tr("Skip this version"), &d);
    auto* later = new QPushButton(WhatsNewDialog::tr("Later"), &d);
    auto* get = new QPushButton(Icons::get("download"), here ? WhatsNewDialog::tr("Update now") : WhatsNewDialog::tr("Download the update"), &d);
    get->setDefault(true);
    row->addWidget(skip);
    row->addStretch(1);
    row->addWidget(later);
    row->addWidget(get);
    for (QPushButton* b : {skip, later, get}) b->setMinimumSize(b->sizeHint().width() + 48, 38);
    lay->addLayout(row);

    QString ready;      // the file, when all of it is here and it is the right one
    QNetworkAccessManager net;
    QNetworkReply* reply = nullptr;
    QFile file;
    QCryptographicHash sum(QCryptographicHash::Sha256);
    bool stopped = false;
    auto failed = [&](const QString& why, bool offerBrowser = true) {
        file.close();
        if (!file.fileName().isEmpty()) QDir(QFileInfo(file.fileName()).absolutePath()).removeRecursively();
        QMessageBox box(QMessageBox::Warning, WhatsNewDialog::tr("A new version of Yeria"), why, QMessageBox::NoButton, &d);
        // (not a file that somebody may have changed on its way)
        QPushButton* browser = offerBrowser ? box.addButton(WhatsNewDialog::tr("Download in the browser"), QMessageBox::AcceptRole) : nullptr;
        box.addButton(offerBrowser ? QMessageBox::Cancel : QMessageBox::Ok);
        box.exec();
        if (browser && box.clickedButton() == browser) openDownload(&d, r);
        d.reject();
    };
    auto download = [&] {
        // a folder of its own, that nobody else knows the name of
        QTemporaryDir dir(QDir::tempPath() + QStringLiteral("/Yeria-update-XXXXXX"));
        dir.setAutoRemove(false);
        file.setFileName(dir.filePath(QStringLiteral("Yeria-setup.exe")));
        if (!dir.isValid() || !file.open(QIODevice::WriteOnly)) return failed(WhatsNewDialog::tr("There is no place for the update in the folder of temporary files."));
        skip->setEnabled(false);
        get->setEnabled(false);
        later->setText(WhatsNewDialog::tr("Cancel"));
        later->setFocus();
        bar->show();
        QNetworkRequest req(r.link);
        req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Yeria"));
        req.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        req.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        req.setTransferTimeout(60000);  // (of silence)
        reply = net.get(req);
        QObject::connect(reply, &QNetworkReply::downloadProgress, bar, [&](qint64 got, qint64 all) {
            if (got > 500LL * 1024 * 1024) reply->abort();
            if (all > 0) bar->setRange(0, 1000), bar->setValue(int(got * 1000 / all));
        });
        QObject::connect(reply, &QNetworkReply::readyRead, &d, [&] {
            const QByteArray part = reply->readAll();
            sum.addData(part);
            if (file.write(part) != part.size()) reply->abort();
        });
        QObject::connect(reply, &QNetworkReply::finished, &d, [&] {
            if (stopped) return;
            const QByteArray part = reply->readAll();
            sum.addData(part);
            const bool written = file.write(part) == part.size() && file.flush() && file.error() == QFileDevice::NoError;
            file.close();
            if (reply->error() != QNetworkReply::NoError || !written) return failed(WhatsNewDialog::tr("The update was not downloaded to its end. Check the internet connection and try again."));
            if (QString::fromLatin1(sum.result().toHex()) != r.sha256) return failed(WhatsNewDialog::tr("The file that arrived is not the one that was published, so it was deleted and nothing was installed."), false);
            ready = file.fileName();
            d.accept();
        });
    };
    QObject::connect(skip, &QPushButton::clicked, &d, [&d] { d.done(2); });
    QObject::connect(later, &QPushButton::clicked, &d, &QDialog::reject);
    QObject::connect(get, &QPushButton::clicked, &d, [&] {
        if (here) download();
        else d.done(3);
    });
    d.resize(560, 430);
    get->setFocus();
    const int answer = d.exec();
    if (reply && ready.isEmpty() && reply->isRunning()) {  // (closed in the middle)
        stopped = true;
        reply->abort();
        file.close();
        QDir(QFileInfo(file.fileName()).absolutePath()).removeRecursively();
    }
    if (answer == 3) openDownload(parent, r);
    if (answer == 2) Updater::skip(r.version);
    return ready;
}

}  // namespace yeria
