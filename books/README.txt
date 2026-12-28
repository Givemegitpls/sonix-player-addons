Books - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/books/ - addon.json has to sit directly
  in that folder, not a level deeper. The tile appears in More.

WHAT IT READS
  Books from <card>/Ebook and its subfolders: EPUB, PDF, XPS/OXPS, FB2/FBZ,
  CBZ/CBR/CBT, TXT, HTML/MD, DOCX/ODT/RTF, and DRM-free MOBI/AZW/AZW3 (imported
  to an EPUB cache). Password-protected/DRM books, DjVu and legacy DOC are not
  supported; scans are shown as images without OCR. PDF/comic pages open in
  the fixed-page viewer: hold a page to open zoom, pan by dragging, use -/+
  on the bottom bar, Close returns to the book.

READING
  The shelf reads Ebook and its subfolders, keeps Recently read, New/Reading/
  Finished badges, search, sort order, named bookmarks/notes, in-book search,
  dictionaries from Ebook/Dictionaries and TTF/OTF fonts from Ebook/Fonts.
  Reading settings live at the top-right corner of the shelf.

BUTTONS
  While a book is open the side buttons belong to the reader (evdev gpio-keys,
  grabbed like the Gravity addon):
    Previous / Next      previous / next page (or chapter/scroll step)
    Play/Pause           open / close the reading menu
    Volume up / down     the Reading settings choice: Volume (normal player
                         volume), Up: Back or Up: Next (page turns)
    Power                short press toggles the screen, long press opens the
                         power menu (forwarded to the player)
  Volume+power combinations are not available while reading. Opening a book
  pauses playback if it was playing; leaving the book keeps it paused.

FILES
  Addons/books/state.ini   positions, history, settings, bookmarks
  Addons/books/cache/      metadata and MOBI import cache
  Addons/books/assets/bin/ sonix_booktool and mobitool (built by tools/native-reader)

SOURCE
  Reader pages and ebook/native layers: lilblock1/Sonix-Books, branch
  codex/common-book-formats, commit 3b450a4a35 (GPL-3.0), including the
  library/search/bookmark/dictionary/font work merged in that branch.
  Native helper: tools/native-reader/booktool.c, build.py, sources.json from
  the same branch and commit; pins MuPDF 1.28.6 (AGPL-3.0), libarchive 3.8.11
  (BSD) and libmobi 0.12 (LGPL-3.0). License texts are collected under
  assets/bin/licenses by the build; see NOTICE.md.
  Adapted for this addon: settings/bookmarks/positions use state.ini in the
  addon folder instead of the player config; addon assets path replaces the
  SD package lookup; fixed pages render at most 480x682 with a 12 MiB MuPDF
  heap (at 960x1280 a scanned manga page needed ~27 MiB and was OOM-killed on
  the 57 MB player; 480x682 uses JPEG subsampling and stays under 10 MiB,
  opaque SMasks are dropped and wide spreads render rotated 90 degrees
  counter-clockwise); buttons use the Gravity addon's evdev grab instead of
  player key hooks; the
  tile icon is an unchanged copy of the player's old ebook.png.

Books - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/books/ - addon.json должен лежать прямо
  в этой папке, не уровнем глубже. Плитка появляется в More.

ЧТО ЧИТАЕТ
  Книги из <card>/Ebook и вложенных папок: EPUB, PDF, XPS/OXPS, FB2/FBZ,
  CBZ/CBR/CBT, TXT, HTML/MD, DOCX/ODT/RTF и MOBI/AZW/AZW3 без DRM (импортируются
  в кэш EPUB). Книги с паролем/DRM, DjVu и старый DOC не поддерживаются; сканы
  показываются картинками без OCR. PDF и комиксы открываются постранично:
  удерживайте страницу для зума, двигайте пальцем, кнопки -/+ внизу, Close
  возвращает к книге.

ЧТЕНИЕ
  Полка читает Ebook и вложенные папки, помнит недавние книги, показывает
  метки New/Reading/Finished, поиск, сортировку, именованные закладки и
  заметки, поиск по книге, словари из Ebook/Dictionaries и шрифты TTF/OTF из
  Ebook/Fonts. Настройки чтения открываются кнопкой в правом верхнем углу
  полки.

КНОПКИ
  Пока книга открыта, боковые кнопки принадлежат читалке (evdev gpio-keys,
  захват как в аддоне Gravity):
    Previous / Next      предыдущая / следующая страница (или глава/шаг)
    Play/Pause           открыть / закрыть меню чтения
    Громкость +/-        выбор в настройках чтения: Volume (обычная громкость),
                         Up: Back или Up: Next (листание страниц)
    Power                короткое нажатие включает/выключает экран, долгое
                         открывает меню питания (передаётся плееру)
  Комбинации power+volume во время чтения недоступны. При открытии книги
  воспроизведение ставится на паузу, при выходе остаётся на паузе.

ФАЙЛЫ
  Addons/books/state.ini   позиции, история, настройки, закладки
  Addons/books/cache/      метаданные и кэш импорта MOBI
  Addons/books/assets/bin/ sonix_booktool и mobitool (собираются tools/native-reader)

ИСТОЧНИК
  Страницы читалки и слои ebook/native взяты из lilblock1/Sonix-Books, ветка
  codex/common-book-formats, commit 3b450a4a35 (GPL-3.0), вместе с работами
  по библиотеке, поиску, закладкам, словарю и шрифтам, слитыми в эту ветку.
  Нативный helper: tools/native-reader/booktool.c, build.py, sources.json из
  того же форка и коммита; закреплены MuPDF 1.28.6 (AGPL-3.0), libarchive
  3.8.11 (BSD) и libmobi 0.12 (LGPL-3.0). Тексты лицензий собираются в
  assets/bin/licenses; см. NOTICE.md.
  Адаптация под аддон: настройки, закладки и позиции лежат в state.ini в папке
  аддона, а не в конфиге плеера; путь к бинарю helper — assets/ аддона вместо
  SD-пакета; фиксированные страницы рисуются максимум 480x682 с кучей MuPDF
  12 МиБ (при 960x1280 скан манги требовал ~27 МиБ и helper убивало OOM на
  57-МБ плеере; при 480x682 MuPDF включает JPEG-субдискретизацию и укладывается
  меньше чем в 10 МиБ, непрозрачные SMask отбрасываются, а широкие развороты
  рисуются повёрнутыми на 90° против часовой стрелки); кнопки взяты по образцу
  evdev-захвата из Gravity вместо хуков плеера; иконка плитки — неизменённая
  копия старого ebook.png плеера.
