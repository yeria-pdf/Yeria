#include "core/Ocr.h"

#include "core/PdfDocument.h"
#include "core/Layout.h"
#include "core/PageTexts.h"
#include "core/Pdfium.h"
#include "core/TrueType.h"

#include <cstring>
#include <QtConcurrent/QtConcurrentMap>
#include <QCoreApplication>
#include <QFile>
#include <QRegularExpression>
#include <QTextBoundaryFinder>
#include <QFuture>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <fpdf_edit.h>

#ifdef YERIA_HAVE_TESSERACT
#include <QDir>
#include <QFileInfo>
#include <tesseract/baseapi.h>
#include <tesseract/resultiterator.h>
#endif

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

namespace yeria {

using namespace winrt;
using namespace winrt::Windows::Media::Ocr;
using namespace winrt::Windows::Graphics::Imaging;

static QString tr(const char* s) { return QCoreApplication::translate("yeria", s); }

namespace {
// Runs fn on a worker thread with an MTA apartment (WinRT .get() is not allowed on STA threads).
template <typename F>
auto inMta(F&& fn) -> decltype(fn()) {
    QFuture<decltype(fn())> f = QtConcurrent::run([fn = std::forward<F>(fn)]() {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (...) {
        }
        return fn();
    });
    f.waitForFinished();
    return f.result();
}

QString hs(const winrt::hstring& h) { return QString::fromWCharArray(h.c_str(), int(h.size())); }
}  // namespace

#ifdef YERIA_HAVE_TESSERACT
// ---------------------------------------------------------------- Tesseract (bundled)
static QString tessDataDir() {
    const QString app = QCoreApplication::applicationDirPath();
    QStringList candidates{app + "/tessdata", app + "/../tessdata"};
    // YERIA_TESSDATA lets users point at other models (e.g. tessdata_best or more languages)
    const QString env = qEnvironmentVariable("YERIA_TESSDATA");
    if (!env.isEmpty()) candidates.prepend(env);
    candidates << app + "/../../third_party/tessdata";  // running from the build folder
    for (const QString& c : candidates) {
        if (QFileInfo(c + "/eng.traineddata").exists()) return QDir(c).absolutePath();
    }
    return {};
}

static QString tessLangName(const QString& code) {
    if (code == "heb") return QStringLiteral("עברית");  // Hebrew
    if (code == "eng") return QStringLiteral("English");
    if (code == "rus") return QStringLiteral("Русский");  // Russian
    if (code == "ara") return QStringLiteral("العربية");
    return code;
}

static QVector<OcrLanguage> tessLanguages() {
    QVector<OcrLanguage> out;
    const QString dir = tessDataDir();
    if (dir.isEmpty()) return out;
    QStringList codes;
    for (const QFileInfo& fi : QDir(dir).entryInfoList({"*.traineddata"}, QDir::Files, QDir::Name)) {
        const QString c = fi.completeBaseName();
        if (c != "osd" && c != "equ" && c != "heb_rashi") codes << c;  // (the letters of Rashi are known by themselves, see readTexts)
    }
    auto label = [](const QStringList& cs) {
        QStringList n;
        for (const QString& c : cs) n << tessLangName(c);
        return n.join(" + ");
    };
    // useful combinations first: mixed Hebrew/English documents are the common case
    if (codes.contains("heb") && codes.contains("eng")) out.push_back({"tess:heb+eng", label({"heb", "eng"})});
    if (codes.contains("rus") && codes.contains("eng")) out.push_back({"tess:rus+eng", label({"rus", "eng"})});
    for (const QString& c : codes) out.push_back({"tess:" + c, tessLangName(c)});
    return out;
}

// `block`: one text, one line under the other (not a page of columns and pictures). `sure`: how sure it is, 0..100
static QVector<OcrLine> ocrImageTesseract(const QImage& src, const QString& langs, QString* error, bool block = false, double* sure = nullptr) {
    QVector<OcrLine> out;
    const QString dir = tessDataDir();
    if (dir.isEmpty()) {
        if (error) *error = tr("The OCR language files (tessdata) are missing.");
        return out;
    }
    tesseract::TessBaseAPI api;
    // debug_file keeps Tesseract's diagnostics out of stdout (the MCP server speaks JSON there)
    std::vector<std::string> vars{"debug_file"}, vals{"NUL"};
    if (api.Init(QDir::toNativeSeparators(dir).toUtf8().constData(), langs.toUtf8().constData(), tesseract::OEM_LSTM_ONLY,
                 nullptr, 0, &vars, &vals, false) != 0) {
        if (error) *error = tr("Cannot load OCR language \"%1\".").arg(langs);
        return out;
    }
    api.SetPageSegMode(block ? tesseract::PSM_SINGLE_BLOCK : tesseract::PSM_AUTO);
    QImage img = src.convertToFormat(QImage::Format_RGB888);
    api.SetImage(img.constBits(), img.width(), img.height(), 3, int(img.bytesPerLine()));
    api.SetSourceResolution(300);
    if (api.Recognize(nullptr) != 0) {
        if (error) *error = tr("Text recognition failed.");
        return out;
    }
    std::unique_ptr<tesseract::ResultIterator> it(api.GetIterator());
    if (!it) return out;
    double sum = 0, letters = 0;
    OcrLine line;
    auto flush = [&]() {
        if (line.words.isEmpty()) return;
        QStringList t;
        for (const auto& w : line.words) t << w.text;
        line.text = t.join(' ');
        out.push_back(std::move(line));
        line = OcrLine();
    };
    do {
        if (it->Empty(tesseract::RIL_WORD)) continue;
        if (it->IsAtBeginningOf(tesseract::RIL_TEXTLINE)) flush();
        std::unique_ptr<char[]> txt(it->GetUTF8Text(tesseract::RIL_WORD));
        if (!txt) continue;
        if (it->Confidence(tesseract::RIL_WORD) < 20.0f) continue;  // noise from pictures / lines
        int x1, y1, x2, y2;
        if (!it->BoundingBox(tesseract::RIL_WORD, &x1, &y1, &x2, &y2)) continue;
        const QString w = QString::fromUtf8(txt.get()).trimmed();
        if (w.isEmpty()) continue;
        sum += it->Confidence(tesseract::RIL_WORD) * w.size();
        letters += w.size();
        line.words.push_back({w, QRectF(x1, y1, x2 - x1, y2 - y1)});
    } while (it->Next(tesseract::RIL_WORD));
    flush();
    if (sure) *sure = letters > 0 ? sum / letters : 0;
    api.End();
    return out;
}
#endif

QVector<OcrLanguage> ocrLanguages() {
    QVector<OcrLanguage> out;
#ifdef YERIA_HAVE_TESSERACT
    out = tessLanguages();
#endif
    out += inMta([]() {
        QVector<OcrLanguage> win;
        try {
            for (auto const& lang : OcrEngine::AvailableRecognizerLanguages())
                win.push_back({hs(lang.LanguageTag()), hs(lang.NativeName()) + QStringLiteral(" (Windows)")});
        } catch (...) {
        }
        return win;
    });
    return out;
}

QString defaultOcrLanguage() {
#ifdef YERIA_HAVE_TESSERACT
    const auto t = tessLanguages();
    if (!t.isEmpty()) return t.first().tag;
#endif
    return {};
}

static QVector<OcrLine> ocrImageMta(const QImage& src, const QString& tag, QString* error) {
    QVector<OcrLine> out;
    try {
        OcrEngine engine{nullptr};
        if (!tag.isEmpty()) {
            winrt::Windows::Globalization::Language lang(winrt::hstring(tag.toStdWString()));
            if (OcrEngine::IsLanguageSupported(lang)) engine = OcrEngine::TryCreateFromLanguage(lang);
        }
        if (!engine) engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            if (error) *error = tr("No OCR language is installed in Windows. Add a language pack (Settings > Time & language > Language) with the Optical character recognition feature.");
            return out;
        }
        QImage img = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        double k = 1.0;
        const int maxDim = int(OcrEngine::MaxImageDimension());
        if (img.width() > maxDim || img.height() > maxDim) {
            k = double(maxDim) / std::max(img.width(), img.height());
            img = img.scaled(int(img.width() * k), int(img.height() * k), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        const uint32_t size = uint32_t(img.sizeInBytes());
        winrt::Windows::Storage::Streams::Buffer buf(size);
        std::memcpy(buf.data(), img.constBits(), size);
        buf.Length(size);
        SoftwareBitmap bmp = SoftwareBitmap::CreateCopyFromBuffer(buf, BitmapPixelFormat::Bgra8, img.width(), img.height(),
                                                                  BitmapAlphaMode::Premultiplied);
        OcrResult res = engine.RecognizeAsync(bmp).get();
        for (auto const& line : res.Lines()) {
            OcrLine l;
            l.text = hs(line.Text());
            for (auto const& w : line.Words()) {
                auto r = w.BoundingRect();
                l.words.push_back({hs(w.Text()), QRectF(r.X / k, r.Y / k, r.Width / k, r.Height / k)});
            }
            out.push_back(std::move(l));
        }
    } catch (const winrt::hresult_error& e) {
        if (error) *error = hs(e.message());
    } catch (const std::exception& e) {
        if (error) *error = QString::fromUtf8(e.what());
    }
    return out;
}

#ifdef YERIA_HAVE_TESSERACT
static QVector<OcrLine> readTexts(const QImage& page, const QString& langs, QString* error);
#endif

QVector<OcrLine> ocrImage(const QImage& image, const QString& tagIn, QString* error) {
    const QString tag = tagIn.isEmpty() ? defaultOcrLanguage() : tagIn;
#ifdef YERIA_HAVE_TESSERACT
    if (tag.startsWith("tess:")) {
        QString e;
        auto r = readTexts(image, tag.mid(5), &e);
        if (r.isEmpty()) {
            double sure = 0;
            r = ocrImageTesseract(image, tag.mid(5), &e, false, &sure);
            // a page in the letters of Rashi
            if (sure < 72 && !r.isEmpty() && tag.contains(QStringLiteral("heb")) && QFileInfo::exists(tessDataDir() + QStringLiteral("/heb_rashi.traineddata"))) {
                double other = 0;
                auto again = ocrImageTesseract(image, QStringLiteral("heb_rashi+heb"), &e, false, &other);
                if (other > sure + 4) {
                    r = again;
                    for (OcrLine& l : r) l.rashi = true;
                }
            }
        }
        if (error) *error = e;
        return r;
    }
#endif
    QString err;
    auto res = inMta([&]() { return ocrImageMta(image, tag, &err); });
    if (error) *error = err;
    return res;
}

#ifdef YERIA_HAVE_TESSERACT
// The letters of a Hebrew text may be those of Rashi: which of the two reads a piece of it better?
static QString lettersOf(const QImage& piece, const QString& langs) {
    if (!langs.split('+').contains(QStringLiteral("heb")) || !QFileInfo::exists(tessDataDir() + QStringLiteral("/heb_rashi.traineddata"))) return langs;
    double square = 0, rashi = 0;
    QString e;
    ocrImageTesseract(piece, QStringLiteral("heb"), &e, true, &square);
    if (square > 88) return QStringLiteral("heb");
    ocrImageTesseract(piece, QStringLiteral("heb_rashi"), &e, true, &rashi);
    // (with the square ones beside it: the words that are explained are written in them)
    return rashi > square + 3 ? QStringLiteral("heb_rashi+heb") : QStringLiteral("heb");
}

// A page of several texts side by side (a page of Gemara, narrow columns): each is read by itself, with nothing else around it.
// The lines come in the order of the texts. Empty: it is not such a page.
static QVector<OcrLine> readTexts(const QImage& page, const QString& langs, QString* error) {
    const bool hebrew = langs.contains(QStringLiteral("heb"));
    const QVector<layout::SideText> texts = layout::sideTexts(page, hebrew);
    if (texts.isEmpty()) return {};
    struct Job {
        QRect rect;
        QVector<QRectF> lines;
        QString langs;
        QVector<OcrLine> read;
        QString error;
        int text = 0;
    };
    QVector<Job> jobs;
    const QImage gray = page.convertToFormat(QImage::Format_Grayscale8);
    // only these lines, the rest of the page is white
    auto picture = [&](const QRect& r, const QVector<QRectF>& lines) {
        QImage out(r.size(), QImage::Format_Grayscale8);
        out.fill(255);
        for (const QRectF& l : lines) {
            const QRect from = l.toAlignedRect().adjusted(-3, -4, 3, 4).intersected(r).intersected(gray.rect());
            for (int y = from.top(); y <= from.bottom(); ++y) std::memcpy(out.scanLine(y - r.top()) + from.left() - r.left(), gray.constScanLine(y) + from.left(), size_t(from.width()));
        }
        return out;
    };
    for (int k = 0; k < texts.size(); ++k) {
        const layout::SideText& t = texts[k];
        // its letters, seen on a few full lines from its middle
        QVector<QRectF> few;
        const int middle = int(t.boxes.size()) / 2;
        for (int l = std::max(0, middle - 3); l < std::min(int(t.boxes.size()), middle + 3); ++l) few << t.boxes[l];
        QRectF around;
        for (const QRectF& f : few) around = around.united(f);
        const QString own = lettersOf(picture(around.toAlignedRect().adjusted(-20, -20, 20, 20), few), langs);
        // pieces of one width
        for (int l = 0; l < t.boxes.size();) {
            int e = l + 1;
            while (e < t.boxes.size() && std::abs(t.columns[e].first - t.columns[l].first) < page.width() * 0.02 && std::abs(t.columns[e].second - t.columns[l].second) < page.width() * 0.02 &&
                   t.boxes[e].top() - t.boxes[e - 1].bottom() < t.boxes[l].height() * 3)
                ++e;
            Job j;
            j.text = k;
            j.lines = t.boxes.mid(l, e - l);
            QRectF r;
            for (const QRectF& b : std::as_const(j.lines)) r = r.united(b);
            j.rect = r.toAlignedRect().adjusted(-20, -20, 20, 20);
            j.langs = own;
            jobs << j;
            l = e;
        }
    }
    // what is in none of them: the head of the page, titles
    {
        QImage rest = gray.copy();
        for (const layout::SideText& t : texts)
            for (const QRectF& b : t.boxes) {
                const QRect r = b.toAlignedRect().adjusted(-2, -3, 2, 3).intersected(rest.rect());
                for (int y = r.top(); y <= r.bottom(); ++y) std::memset(rest.scanLine(y) + r.left(), 255, size_t(r.width()));
            }
        Job j;
        j.text = -1;
        j.rect = rest.rect();
        j.langs = langs;
        QString e;
        j.read = ocrImageTesseract(rest, langs, &e);
        jobs.prepend(j);
    }
    QtConcurrent::blockingMap(jobs, [&](Job& j) {
        if (j.text < 0) return;
        j.read = ocrImageTesseract(picture(j.rect, j.lines), j.langs, &j.error, true);
        for (OcrLine& l : j.read) {
            l.rashi = j.langs.startsWith(QStringLiteral("heb_rashi"));
            for (OcrWord& w : l.words) w.rect.translate(j.rect.topLeft());
        }
    });
    QVector<OcrLine> out;
    for (const Job& j : std::as_const(jobs)) {
        if (!j.error.isEmpty() && error) *error = j.error;
        out += j.read;
    }
    return out;
}
#endif

// PDF text is drawn glyph by glyph left to right, and text extraction applies the bidi
// algorithm to that visual order. A right-to-left word must therefore be stored reversed
// (by grapheme cluster, so Hebrew points and Arabic marks stay on their letter).
static QString toVisualOrder(const QString& wordIn) {
    // drop bidi control marks (LRM/RLM/embeddings/isolates) - they carry no text and
    // Tesseract adds them around words in right-to-left lines
    QString word;
    for (const QChar c : wordIn) {
        const ushort u = c.unicode();
        if (u == 0x200E || u == 0x200F || u == 0x061C || (u >= 0x202A && u <= 0x202E) || (u >= 0x2066 && u <= 0x2069)) continue;
        word += c;
    }
    bool rtl = false;
    for (const QChar c : word) {
        const auto d = c.direction();
        if (d == QChar::DirR || d == QChar::DirAL) {
            rtl = true;
            break;
        }
    }
    if (!rtl) return word;
    QStringList clusters;
    QTextBoundaryFinder bf(QTextBoundaryFinder::Grapheme, word);
    int start = 0;
    while (bf.toNextBoundary() != -1) {
        clusters << word.mid(start, bf.position() - start);
        start = bf.position();
    }
    QString out;
    for (auto it = clusters.crbegin(); it != clusters.crend(); ++it) {
        QString g = *it;
        // mirror paired punctuation when it changes side
        if (g == "(") g = ")";
        else if (g == ")") g = "(";
        else if (g == "[") g = "]";
        else if (g == "]") g = "[";
        out += g;
    }
    // numbers and English words inside a Hebrew word ("\u05EA\u05E9\u05E2\"\u05D1-2012") are drawn from the left like anywhere else
    static const QRegularExpression ltr(QStringLiteral("[0-9A-Za-z]+(?:[.,/:][0-9A-Za-z]+)*"));
    for (auto it = ltr.globalMatch(out); it.hasNext();) {
        const auto m = it.next();
        QString run = m.captured();
        std::reverse(run.begin(), run.end());
        out.replace(m.capturedStart(), run.size(), run);
    }
    return out;
}

static QByteArray loadUnicodeFont() {
    const char* candidates[] = {"C:/Windows/Fonts/arial.ttf", "C:/Windows/Fonts/segoeui.ttf", "C:/Windows/Fonts/tahoma.ttf"};
    for (const char* c : candidates) {
        QFile f(QString::fromLatin1(c));
        if (!f.open(QIODevice::ReadOnly)) continue;
        const QByteArray data = f.readAll();
        if (const ttf::Font font = ttf::parse(data); !font.valid || font.right != FontRight::Forbidden) return data;
    }
    return {};
}

bool ocrDocument(PdfDocument& doc, const QList<int>& pages, const QString& tag, int dpi,
                 const std::function<bool(int, int)>& progress, QString* error, int* wordsAdded) {
    QByteArray fontData = loadUnicodeFont();
    if (fontData.isEmpty()) {
        if (error) *error = tr("No suitable font found");
        return false;
    }
    doc.checkpoint(tr("Recognize text (OCR)"));
    int added = 0;
    FPDF_FONT font = nullptr;
    // (the words in the letters of Rashi are kept in a font of such letters: what becomes of the page later, a Word file, is written in them too)
    FPDF_FONT rashi = nullptr;
    QByteArray rashiData;
    for (int i = 0; i < pages.size(); ++i) {
        if (progress && !progress(i, pages.size())) break;
        const int pg = pages[i];
        // (some scanners make pages of a metre: such a picture would be too large, and has no more in it)
        const QSizeF paper = doc.pageSize(pg);
        const double scale = std::min(dpi / 72.0, 5200.0 / std::max({1.0, paper.width(), paper.height()}));
        QImage img = doc.render(pg, scale, false);
        if (img.isNull()) {
            if (error && error->isEmpty()) *error = tr("Page %1 could not be read as a picture.").arg(pg + 1);
            continue;
        }
        QString err;
        QVector<OcrLine> lines = ocrImage(img, tag, &err);
        if (!err.isEmpty() && lines.isEmpty()) {
            if (error) *error = err;
            if (i == 0) return false;
            continue;
        }
        YERIA_PDFIUM_LOCK;
        auto core = doc.core();
        if (!font) {
            font = FPDFText_LoadFont(core->doc, reinterpret_cast<const uint8_t*>(fontData.constData()), uint32_t(fontData.size()),
                                     FPDF_FONT_TRUETYPE, true);
            if (!font) {
                if (error) *error = tr("Cannot load font into the document");
                return false;
            }
        }
        FPDF_PAGE page = core->page(pg);
        if (!page) continue;
        if (!rashi && std::any_of(lines.cbegin(), lines.cend(), [](const OcrLine& l) { return l.rashi; })) {
            if (QFile f(QStringLiteral(":/fonts/YeriaRashi-Regular.ttf")); f.open(QIODevice::ReadOnly)) rashiData = f.readAll();
            if (!rashiData.isEmpty()) rashi = FPDFText_LoadFont(core->doc, reinterpret_cast<const uint8_t*>(rashiData.constData()), uint32_t(rashiData.size()), FPDF_FONT_TRUETYPE, true);
        }
        // (a page that was read before, by some other program: the new reading takes the place of the old one)
        if (QVector<void*> old; !lines.isEmpty() && layout::isScannedPage(doc, pg, &old))
            for (void* o : std::as_const(old))
                if (FPDFPage_RemoveObject(page, static_cast<FPDF_PAGEOBJECT>(o))) FPDFPageObj_Destroy(static_cast<FPDF_PAGEOBJECT>(o));
        PageGeom g = core->geom(pg);
        for (const OcrLine& line : lines) {
            // (the words of a line stand on one line, as high as most of them)
            QVector<double> tops, feet;
            for (const OcrWord& w : line.words) tops << w.rect.top(), feet << w.rect.bottom();
            std::sort(tops.begin(), tops.end());
            std::sort(feet.begin(), feet.end());
            const double top = tops.isEmpty() ? 0 : tops[tops.size() / 2], foot = feet.isEmpty() ? 0 : feet[feet.size() / 2];
            for (OcrWord w : line.words) {
                if (line.words.size() > 2 && std::abs(w.rect.top() - top) < (foot - top) * 0.6 && std::abs(w.rect.bottom() - foot) < (foot - top) * 0.6) w.rect.setTop(top), w.rect.setBottom(foot);
                if (w.text.trimmed().isEmpty()) continue;
                QRectF vr(w.rect.topLeft() / scale, w.rect.size() / scale);
                const bool own = line.rashi && rashi && std::all_of(w.text.cbegin(), w.text.cend(), [](QChar c) { return c.unicode() >= 0x5D0 && c.unicode() <= 0x5EA; });  // (there are no other signs in it)
                FPDF_PAGEOBJECT t = FPDFPageObj_CreateTextObj(core->doc, own ? rashi : font, 10.0f);
                if (!t) continue;
                FPDFText_SetText(t, wide(toVisualOrder(w.text)));
                FPDFTextObj_SetTextRenderMode(t, FPDF_TEXTRENDERMODE_INVISIBLE);
                float l, b, r, tp;
                if (!FPDFPageObj_GetBounds(t, &l, &b, &r, &tp) || r - l <= 0 || tp - b <= 0) {
                    FPDFPageObj_Destroy(t);
                    continue;
                }
                double m[6];
                g.stampMatrix(vr, m);
                FPDFPageObj_Transform(t, 1, 0, 0, 1, -l, -b);
                FPDFPageObj_Transform(t, vr.width() / (r - l), 0, 0, vr.height() / (tp - b), 0, 0);
                FPDFPageObj_Transform(t, m[0], m[1], m[2], m[3], m[4], m[5]);
                FPDFPage_InsertObject(page, t);
                ++added;
            }
        }
        FPDFPage_GenerateContent(page);
        core->closePage(pg);
        doc.notifyPageChanged(pg);
    }
    if (font) {
        YERIA_PDFIUM_LOCK;
        FPDFFont_Close(font);
        if (rashi) FPDFFont_Close(rashi);
    }
    if (progress) progress(pages.size(), pages.size());
    if (wordsAdded) *wordsAdded = added;
    return true;
}

}  // namespace yeria
