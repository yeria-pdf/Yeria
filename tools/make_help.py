"""The guide on the site (docs/help.html), from the one that is in the program (resources/help/he.md).

python tools/make_help.py
The names of the commands and their keys: tools/help_commands_he.txt, which the program writes itself (ui/UiScript, "keylist FILE").
"""
import html
import os
import re

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
read = lambda *p: open(os.path.join(ROOT, *p), encoding="utf-8").read().replace("\r", "")


def plain(name):
    return name.rstrip(".…").strip()


rows = [r.split("|") for r in read("tools", "help_commands_he.txt").strip().split("\n")]
commands = {r[0]: r for r in rows if r[0] != "write"}
key = lambda k: "\x01" + k.replace("PgDown", "Page Down").replace("PgUp", "Page Up").replace("Return", "Enter") + "\x02"
entry = lambda r: "- **%s** %s" % (plain(r[2]), key(r[3]))

text = read("resources", "help", "he.md")
text = text.replace("{all-keys}", "\n".join(entry(r) for r in rows if r[0] != "write" and r[3]))
common = {commands[c][3] for c in ("file.save", "file.saveAs", "edit.undo", "edit.redo", "edit.find", "edit.findNext", "view.zoomIn", "view.zoomOut")}
text = text.replace("{writer-keys}", "\n".join(entry(r) for r in rows if r[0] == "write" and r[3] not in common))


def name(m):
    r = commands[m.group(1)]  # (a name that no command has stops here)
    return plain(r[1]) + " > " + plain(r[2]) + (" (" + key(r[3]) + ")" if r[3] else "")


text = re.sub(r"\{([a-zA-Z]+\.[a-zA-Z]+)\}", name, text)


def inline(s):
    s = html.escape(s, quote=False)
    s = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", s)
    s = re.sub(r"\[([^\]]+)\]\((https://[^)]+)\)", r'<a href="\2">\1</a>', s)
    s = re.sub("\\(\x01(.*?)\x02\\)", '<span class="k">(\x01\\1\x02)</span>', s)  # (a bracket stays with its keys)
    return s.replace("\x01", '<kbd dir="ltr">').replace("\x02", "</kbd>")


def body(lines):
    out, kind = [], None
    for l in lines + [""]:
        m = re.match(r"(- |\d+\. )(.*)", l)
        now = None if not m else "ul" if m.group(1) == "- " else "ol"
        if kind and now != kind:
            out.append("</%s>" % kind)
            kind = None
        if now and not kind:
            out.append("<%s>" % now)
            kind = now
        if m:
            out.append("<li>%s</li>" % inline(m.group(2)))
        elif l.strip():
            out.append("<p>%s</p>" % inline(l))
    return "\n".join(out)


sections, links = [], []
for i, part in enumerate(text.split("\n## ")[1:], 1):
    title, rest = part.split("\n", 1)
    faq = title.startswith("שאלות")
    ident = "faq" if faq else "keys" if title.startswith("קיצורי") else "s%d" % i
    links.append('<li><a href="#%s">%s</a></li>' % (ident, inline(title)))
    chunks = rest.split("\n### ")
    inside = body(chunks[0].split("\n"))
    for c in chunks[1:]:
        q, a = c.split("\n", 1)
        if faq:
            inside += "\n<details>\n<summary>%s</summary>\n%s\n</details>" % (inline(q), body(a.split("\n")))
        else:
            inside += "\n<h3>%s</h3>\n%s" % (inline(q), body(a.split("\n")))
    sections.append('<section id="%s"%s>\n<h2>%s</h2>\n%s\n</section>' % (ident, ' class="keys"' if ident == "keys" else "", inline(title), inside))

page = """<!doctype html>
<html lang="he" dir="rtl">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>מדריך ליריעה – איך עורכים PDF, קיצורי מקלדת, שאלות ותשובות</title>
<meta name="description" content="איך מתקנים טקסט ב-PDF, ממלאים טופס, חותמים, ממירים לוורד וכותבים מסמך ביריעה. קיצורי מקלדת ושאלות ותשובות.">
<link rel="icon" href="icon.svg" type="image/svg+xml">
<link rel="canonical" href="https://yeria-pdf.github.io/Yeria/help.html">
<link rel="stylesheet" href="style.css">
</head>
<body>
<nav class="top"><a class="brand" href="./"><img src="icon.svg" alt="" width="32" height="32">יריעה</a><a href="help.html" aria-current="page">מדריך</a><a href="help.html#faq">שאלות ותשובות</a><a href="https://github.com/yeria-pdf/Yeria">GitHub</a></nav>
<main class="guide">
<aside aria-label="נושאים"><h2>נושאים</h2><ol>
%s
</ol></aside>
<article>
<h1>מדריך ליריעה</h1>
<p class="lead">המדריך הזה נמצא גם בתוך התוכנה, עם חיפוש: לוחצים <kbd>F1</kbd>.</p>
%s
</article>
</main>
<footer><p><a href="./">לדף ההורדה</a> · <a href="policy.html">פרטיות וחתימה</a></p></footer>
</body>
</html>
""" % ("\n".join(links), "\n\n".join(sections))
open(os.path.join(ROOT, "docs", "help.html"), "w", encoding="utf-8", newline="\n").write(page)
print("docs/help.html: %d subjects, %d letters" % (len(sections), len(page)))
