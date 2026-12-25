The dictionary of vowel signs (resources/niqqud.dat, resources/niqqud-near.dat).

In an empty folder, with the scripts of this one beside `src`:

    git clone --depth 1 https://github.com/openscriptures/morphhb src/morphhb
    git clone --depth 1 --filter=blob:none --sparse https://github.com/projectbenyehuda/public_domain_dump src/by   (then: git sparse-checkout set txt)
    curl -o src/hewikt.xml.bz2 https://dumps.wikimedia.org/hewiktionary/latest/hewiktionary-latest-pages-articles.xml.bz2
    python build.py        counts the words (one text in twenty is kept aside, to measure with)
    python make.py         the readings of each word, also in full spelling      -> words.txt
    python neighbours.py   the words beside a word that say which reading is meant, and how often the result is right -> near-2.txt
    python pack.py ../../resources

`mine.txt`: everyday words that those texts do not have. Whose the texts are: licenses/niqqud/SOURCES.txt.
