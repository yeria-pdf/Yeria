// Yeria - is there a newer version? Asks GitHub for the latest published release, at most once a
// day (or when the person asks). Nothing is downloaded or installed by itself, only when the person says so
// (ui/WhatsNew, showUpdate). Off in Preferences: no request is made.
#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;

namespace yeria {

class Updater : public QObject {
    Q_OBJECT
public:
    struct Release {
        QString version;  // "0.3.0"
        QString notes;    // what is new, as written on GitHub (not to be trusted)
        QUrl link;        // the setup file, or the page of the release
        QString sha256;   // of the setup file, as GitHub counted it when the file was put there (empty: not known)
        bool isValid() const { return !version.isEmpty(); }
    };
    enum class Outcome { Newer, UpToDate, NonePublished, Failed };

    explicit Updater(QObject* parent = nullptr);

    static bool automatic();  // the setting: off until the person was asked
    static bool asked();
    static void setAutomatic(bool on);
    // A newer version known from an earlier check (not one the person chose to skip)
    static Release known();
    static void skip(const QString& version);
    // This copy was put here by the setup program (and not unpacked by hand): it can be replaced by the next one
    static bool installed();

    void checkIfDue();  // once a day, silently
    void check();       // now

signals:
    void finished(yeria::Updater::Outcome outcome);

private:
    QNetworkAccessManager* m_net = nullptr;
    bool m_busy = false;
};

}  // namespace yeria
