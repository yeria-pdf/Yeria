// Yeria
#pragma once

#include <QGuiApplication>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QTextOption>

namespace yeria {

// A box of several lines writes in the direction of the program (Qt puts Hebrew at the left of it)
inline void inDirection(QPlainTextEdit* e) {
    QTextOption o = e->document()->defaultTextOption();
    o.setTextDirection(QGuiApplication::layoutDirection());
    o.setAlignment((o.textDirection() == Qt::RightToLeft ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignAbsolute);
    e->document()->setDefaultTextOption(o);
}

}  // namespace yeria
