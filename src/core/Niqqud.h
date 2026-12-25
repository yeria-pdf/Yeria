// Yeria - vowel signs for Hebrew words, from a dictionary: every word that was found with its signs in the Bible, in the works
// of Project Ben-Yehuda and in the Hebrew Wiktionary (tools/niqqud makes it), and how often it was read so. A word with several
// readings gets the most frequent, and is said to be unsure: the person chooses. Nothing is sent anywhere.
#pragma once

#include <QString>
#include <QVector>

namespace yeria::niqqud {

bool isSign(QChar c);    // a vowel sign, a dagesh, the dot of a shin
bool isLetter(QChar c);
QString bare(const QString& word);
bool same(const QString& a, const QString& b);  // whatever the order in which the signs of a letter are kept

struct Reading {
    QString word;
    double share = 0;  // of the times that it was seen
};
// The readings of a word, the most frequent first; also of a word with letters before it (ובמכתב) that is not in the dictionary
// by itself. Empty: not known. `sure`: there is one reading in nine of ten times, or the word before it or after it says which
QVector<Reading> readings(const QString& word, bool* sure = nullptr, const QString& before = {}, const QString& after = {});

struct Word {
    int start = 0, length = 0;
    QString pointed;  // empty: not known
    bool sure = false;
};
// the words of a text that have no signs yet
QVector<Word> point(const QString& text);
QVector<QPair<int, int>> words(const QString& text);  // every Hebrew word: where it begins, its length

// A word that the person pointed and the dictionary does not have is remembered on this computer
void setOwnFile(const QString& path);
void learn(const QString& pointedWord);

}  // namespace yeria::niqqud
