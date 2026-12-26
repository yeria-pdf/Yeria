// Yeria - "What's new": shown once after installing and after every update, and from the Help menu.
// For each version, add an entry at the top of releases() in WhatsNew.cpp.
#pragma once

#include "app/Updater.h"

#include <QDialog>

namespace yeria {

class WhatsNewDialog : public QDialog {
    Q_OBJECT
public:
    // What came after the version `since` (empty: only the latest); `all`: every version
    WhatsNewDialog(const QString& since, bool all, QWidget* parent = nullptr);

    // Opens it if this version was not shown yet (`oldUser`: Yeria ran here before)
    static void showOnce(QWidget* parent, bool oldUser);
};

// "Version X is out": what is new in it, and the update. When the person wants it now, the setup file is downloaded here and
// compared with what GitHub counted; its path is returned (empty: not now, or the browser downloads it). It is not started.
QString showUpdate(QWidget* parent, const Updater::Release& r);

}  // namespace yeria
