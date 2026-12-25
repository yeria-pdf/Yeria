#include "ui/WordsBar.h"

#include "app/Icons.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMenu>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <cmath>

namespace yeria {

void addWordsBar(QMenu* m, const WordsLook& now, QAbstractItemModel* fonts, const WordsActions& run) {
    auto* w = new QWidget(m);
    auto* rows = new QVBoxLayout(w);
    rows->setContentsMargins(8, 6, 8, 6);
    rows->setSpacing(4);
    auto* first = new QHBoxLayout;
    auto* second = new QHBoxLayout;
    rows->addLayout(first);
    rows->addLayout(second);
    auto* family = new QComboBox(w);
    family->setAccessibleName(QCoreApplication::translate("yeria::WriterWindow", "Font"));
    family->setToolTip(QCoreApplication::translate("yeria::WriterWindow", "Font of the selected words"));
    family->setObjectName(QStringLiteral("menuFont"));
    family->setModel(fonts);
    family->setMinimumContentsLength(12);
    family->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    family->setCurrentIndex(family->findText(now.family, Qt::MatchFixedString));
    if (family->currentIndex() < 0) family->setPlaceholderText(now.family);
    first->addWidget(family, 1);
    auto* size = new QComboBox(w);
    size->setEditable(true);
    size->setInsertPolicy(QComboBox::NoInsert);
    size->setObjectName(QStringLiteral("menuSize"));
    size->setAccessibleName(QCoreApplication::translate("yeria::WriterWindow", "Size"));
    size->setToolTip(QCoreApplication::translate("yeria::WriterWindow", "Size of the selected words"));
    for (int v : {8, 9, 10, 11, 12, 14, 16, 18, 20, 22, 24, 28, 36, 48, 72}) size->addItem(QString::number(v));
    size->setMinimumContentsLength(4);
    size->setEditText(QString::number(std::round(now.size * 10) / 10));
    first->addWidget(size);
    QObject::connect(family, &QComboBox::activated, m, [run, m, family] {
        const QString name = family->currentText();
        m->close();
        run.family(name);
    });
    auto sized = [run, m, size] {
        const double v = size->currentText().toDouble();
        m->close();
        if (v > 0) run.size(v);
    };
    QObject::connect(size, &QComboBox::activated, m, sized);
    QObject::connect(size->lineEdit(), &QLineEdit::returnPressed, m, sized);
    // (these stay open, for more than one)
    auto button = [&](const QString& icon, const QString& text, bool on, const std::function<void(bool)>& change) {
        auto* b = new QToolButton(w);
        b->setIcon(Icons::get(icon));
        b->setIconSize({20, 20});
        b->setAutoRaise(true);
        b->setCheckable(true);
        b->setChecked(on);
        b->setToolTip(text);
        b->setObjectName(QStringLiteral("menu-") + icon);
        b->setAccessibleName(text);
        QObject::connect(b, &QToolButton::toggled, m, change);
        second->addWidget(b);
    };
    button("bold", QCoreApplication::translate("yeria::WriterWindow", "Bold"), now.bold, run.bold);
    button("italic", QCoreApplication::translate("yeria::WriterWindow", "Italic"), now.italic, run.italic);
    button("underline", QCoreApplication::translate("yeria::WriterWindow", "Underline"), now.underline, run.underline);
    second->addSpacing(6);
    for (const auto& [c, name] : {std::pair<QColor, QString>{QColor("#000000"), QCoreApplication::translate("yeria::WriterWindow", "Black")}, {QColor("#b3261e"), QCoreApplication::translate("yeria::WriterWindow", "Red")}, {QColor("#1f4e9e"), QCoreApplication::translate("yeria::WriterWindow", "Blue")}, {QColor("#1d7a46"), QCoreApplication::translate("yeria::WriterWindow", "Green")}, {QColor("#c2560a"), QCoreApplication::translate("yeria::WriterWindow", "Orange")}}) {
        auto* b = new QToolButton(w);
        b->setIcon(Icons::colorSwatch(c));
        b->setAutoRaise(true);
        b->setToolTip(name);
        b->setAccessibleName(name);
        QObject::connect(b, &QToolButton::clicked, m, [run, m, c = c] {
            m->close();
            run.ink(c);
        });
        second->addWidget(b);
    }
    second->addStretch(1);
    auto* a = new QWidgetAction(m);
    a->setDefaultWidget(w);
    QAction* top = m->actions().value(0);
    m->insertAction(top, a);
    m->insertSeparator(top);
}

}  // namespace yeria
