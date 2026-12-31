# A guide to Yeria

## Getting started

The opening screen has a large button for each task. Click what you want to do and choose a file.

- **To open a file:** "Open a file", or drag it into the window. Word, Excel, PowerPoint, e-books (EPUB) and pictures too.
- **To go one step back:** {edit.undo}. Several steps can be taken back.
- **To save:** {file.save}. To leave the original as it was: {file.saveAs}.
- **Is everything too small?** On the opening screen, press + beside "Display size". The whole program grows, up to 250%.

Keep a copy of an important document before you change it.

## Correcting text in a PDF

1. Double-click the word.
2. Correct it.
3. Press Enter, or click elsewhere on the page.

- When a line is added, what is under it moves down if the page has room.
- The bar over the text changes font, size, colour and bold.
- **To replace a word in the whole document:** {edit.replace}.
- **To add text in an empty place:** {tool.textBox}, and click where it should be.
- **To move or delete a picture:** {tool.editObjects}.

When the document is a scan, its words are a picture and cannot be corrected. A word can be covered: put a text box with a white background over it.

## Filling in a form

- **A form with fields:** click a field and type. Tab goes to the next one.
- **A form without fields:** {forms.prepare}. Yeria finds the lines and boxes and makes them places to type in.
- **Your own details:** {forms.myDetails}. Write your name, ID number, address and phone once, and they go into the right fields of every form. They are kept encrypted, only on your computer.
- **So that nothing can be changed any more:** {pages.flatten}.

## Signing

**By hand:** {comment.mySignature}. Draw it or choose a picture, and click where it should be. Drag it to move it, drag a corner to change its size.

**Digitally:** {protect.sign}. It proves that the document was not changed after you signed. A smart card, a certificate file, or an ID that Yeria makes for you.

The ID that Yeria makes is not a certified signature as the law defines it. A document that needs one requires a certificate from an authorised body.

## Writing a new document

1. Press "Write a document" and choose a template: a letter, a report, a contract and others.
2. Write on the page itself.
3. Press "How it will be printed" to see the pages exactly as they will be.
4. Press "Save PDF".

- **A picture, a table, a footnote, a table of contents:** the button "Insert".
- **Page numbers, margins and font:** the button "Page and font".
- **A template of your own:** "Add a template" takes a letter paper from Word or a PDF. "Save as a template" keeps the document you wrote.
- **To go on writing a document that you saved:** open the PDF, and then {file.continueWriting}.

## Scans and recognizing text

A scan is a picture, so nothing in it can be found or copied. {tools.ocr} reads the words and puts them under the picture. The page looks the same, but it can be searched and copied.

- It reads Hebrew, English and Russian, and the letters of Rashi, on your own computer.
- **Is the text that came with the scan bad?** Run it again, and Yeria asks whether to read the pages anew.
- A blurred scan will have mistakes. 300 dpi or more gives better results.
- **To scan straight into Yeria:** {file.fromScanner}.

## To Word, to Excel and back

- **PDF to Word:** {convert.toWord}.
- **Tables to Excel:** {convert.toExcel}. Numbers stay numbers.
- **Word, Excel or PowerPoint to PDF:** {convert.fromOffice}. A Word file (docx) opens without Office too, but may look a little different. Excel and PowerPoint need Office or LibreOffice.
- **Pictures to PDF:** {file.fromImages}.
- **PDF to an e-book (EPUB):** {convert.toEpub}. For reading on a phone or an e-reader: the letters can be made larger, and the lines fit the screen. A scan needs text recognition first.
- **An e-book to PDF:** {convert.fromEpub}, or simply open the file. For Word, go on from there with "PDF to Word". A book that is protected against copying (DRM) does not open.
- **From inside Word:** {tools.wordAddin} adds a "Yeria" tab to Word.

A scanned document needs its text recognized first: {tools.ocr}.

## Printing

1. {file.print}, or the printer on the toolbar.
2. Choose which pages: "All pages", "Current page" (only the one that is open now), or "Pages" and write their numbers.
3. Press "Print".

- **One page:** go to it, open the print window and choose "Current page".
- **Some pages:** write for example 5-8, or 1, 3, 7.
- Under the choice it says how many pages will be printed, and beside it you see them.
- **From the side bar:** mark pages in the small pictures, press the right button of the mouse and choose "Print pages".
- **A paper tray, staples and other things of your printer:** "More settings of the printer".

## Pages: order, joining and splitting

- **To change the order:** drag the small pictures of the pages in the side bar ({view.sidebar}).
- **To join several files:** {file.combine}.
- **To take pages out into a new file:** {pages.extract}. To split all of it: {pages.split}.
- **To delete:** {pages.delete}. **To rotate:** {pages.rotate}.
- **Page numbers:** {pages.headerFooter}. **A watermark:** {pages.watermark}.
- **Is the file too large for an e-mail?** {tools.compress}.

## Comments and proofreading

- **To highlight:** {tool.highlight}, and select the words.
- **A note:** {tool.note}.
- **Proofreading:** {comment.proofread}. Select words and type the right ones; Delete strikes them out; a click between letters adds. Whoever gets the file sees every correction.
- **All the comments in a list:** {comment.list}.
- **To compare two versions:** {tools.compare}.

## Before sending: redaction, password and a check

- **Real redaction:** {tool.redact}. Mark what has to disappear, and then {protect.applyRedactions}. The words are deleted from the file. A black box that is drawn over text only covers it, and what is under it can be copied.
- **A password:** {protect.password}. Keep it: it cannot be recovered.
- **To check the file:** {file.checkBeforeSending}. Yeria finds hidden words, forgotten comments, empty fields and names inside the file.

## Comfortable reading

- **Large text that fits the window:** {view.reading}.
- **Reading aloud:** {view.readAloud}.
- **Colours:** {view.theme}, or View > Page colours.
- **Full screen:** {view.fullScreen}.
- The whole program works from the keyboard and with a screen reader.
- **So that your document is accessible too:** {tools.accessibility}.

## Keyboard shortcuts

They can be changed: {edit.shortcuts}.

{all-keys}

### While writing a document

{writer-keys}

### On the page

- **Space, Page Down:** the next page
- **Home, End:** the beginning, the end of the document
- **Tab:** the next field of a form
- **Esc:** leaves the tool or the selection
- **Delete:** deletes what is selected

## Questions and answers

### How do I print only one page of a long document?

Go to the page, open the print window ({file.print}) and choose "Current page". Or choose "Pages" and write its number.

### Is Yeria really free?

Yes, with no advertisements and no paid version. The code is open, and everybody can read it.

### Are my documents sent anywhere?

No, everything is done on your computer. If you agreed, once a day Yeria asks GitHub whether there is a new version; you can change this: {edit.preferences}. If you connected an AI program such as Claude, the text that it reads may be sent to the company that runs it.

### Why did Windows show a blue window during the installation?

Because the setup file has no digital signature yet. Check that it came from Yeria's own site, press "More info" and then "Run anyway".

### How do I update?

When a new version comes out, an "Update" button appears at the top. Press it, and then "Update now". To ask right away: {help.updates}.

### Why can the text of my file not be corrected?

It is probably a scan: see "Scans and recognizing text". A document that is protected from editing needs its password.

### I corrected a word and it looks a little different. Why?

The font of the document sometimes does not have all of the letters. Yeria then uses a similar one, and says so at the bottom of the window.

### I forgot the password of a file. Can Yeria open it?

No. Whoever knows the password can remove it: {protect.removeSecurity}.

### The computer went off in the middle of my work. Is it lost?

Probably not. When Yeria is opened again it offers to recover documents that were not saved.

### Is there a Yeria for Mac or for a phone?

No. It needs 64-bit Windows 10 or 11.

## A problem? An idea?

- **From inside the program:** {help.report}. Yeria prepares a report with the technical details, without personal information.
- **On the project's site:** [report a problem](https://github.com/yeria-pdf/Yeria/issues/new?template=bug.yml) or [ask for something new](https://github.com/yeria-pdf/Yeria/issues/new?template=feature.yml). It needs a free GitHub account, and what is written there is seen by everybody. Do not attach private documents.
- **Do you like Yeria?** [A star on the project's page](https://github.com/yeria-pdf/Yeria) helps others to find it.
