// Yeria - the guide (Help > Guide, F1): subjects at the side, the words beside them, and a search. The text is in
// resources/help/<language>.md; the names of the commands and their keys in it are those of the program itself.
#pragma once

#include <QDialog>
#include <QStringList>
#include <QVector>

class QLineEdit;
class QListWidget;
class QTextBrowser;

namespace yeria {

class HelpWindow : public QDialog {
    Q_OBJECT
public:
    explicit HelpWindow(QWidget* parent = nullptr);
    static void open(QWidget* parent);  // the one that is open already, or a new one

    // The guide in Markdown, with the names of the commands in it. `unknown`: names that are not of any command (a test)
    static QString guide(const QString& language, QStringList* unknown = nullptr);

private:
    void show(int row);
    void find(const QString& words);
    struct Subject {
        QString title, text;
    };
    QVector<Subject> m_subjects;
    QLineEdit* m_search;
    QListWidget* m_list;
    QTextBrowser* m_text;
};

}  // namespace yeria
