iPod - an addon for the Sonix Player (TempoTec V3 Analog)

WHAT THIS IS
  A skin of the player in the shape of a classic iPod: an LCD panel with the
  sleeve and its reflection, and a click wheel that scrolls the library, plays
  and changes the volume. The music is the player's own; the page only drives
  it, so the queue, the modes and the star keep working as usual.

  Taken from Rage-os (https://github.com/hkhrithik007/Rage-os,
  sonix-player/src/gui/nowplaying/ipodmode.*), GPL-3.0. Changed for this addon:
  the Rage-os shell helpers are replaced by the player's own; the header and
  the title use the non-bold faces the player exports; Cover Flow borrows the
  player's album-carousel cover slots instead of a range of its own.

INSTALL
  These files belong in <card>/Addons/ipod/ - addon.json has to sit directly in
  that folder, not a level deeper. The tile appears in Music when the card is
  read; a restart is normally not needed.

CONTROLS
  Tap the wheel's centre       select
  Turn the wheel               scroll a list; change the volume on Now Playing
  Tap the top of the wheel     MENU (back)
  Tap left / right             previous / next track
  Tap the bottom of the wheel  play / pause
  Tap the LCD                  leave the addon

SETTINGS
  The main menu has a Settings item with two choices; tap the wheel's centre to
  change the highlighted one. They are kept in Addons/ipod/settings.ini.
    Theme: System / Dark / Light  - System follows the player's theme
                                    (Settings > Appearance); Dark and Light
                                    override it. The LCD repaints at once.
    Wheel: Slow / Normal / Fast   - how far one turn of the wheel moves the
                                    list and the volume.

FILES
  One file: Addons/ipod/settings.ini, holding the theme and wheel speed. No
  cache; the library it browses is the player's own.

FULL INSTRUCTIONS
  docs/SETUP.md in the addons repository.

LICENCE
  GPL-3.0, the same as the player. The page comes from Rage-os, GPL-3.0.

iPod - аддон для Sonix Player (TempoTec V3 Analog)

ЧТО ЭТО
  Скин плеера в виде классического iPod: LCD-панель с обложкой и её отражением
  и клик-вил, которым листается библиотека, включается музыка и меняется
  громкость. Музыка — самого плеера; страница только управляет им, поэтому
  очередь, режимы и звёздочка работают как обычно.

  Взято из Rage-os (https://github.com/hkhrithik007/Rage-os,
  sonix-player/src/gui/nowplaying/ipodmode.*), GPL-3.0. Изменено для аддона:
  помощники шелла Rage-os заменены на собственные средства плеера; заголовок и
  название используют нежирные шрифты, которые плеер экспортирует; Cover Flow
  занимает слоты обложек карусели альбомов плеера, а не собственный диапазон.

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/ipod/ - addon.json должен лежать прямо в
  этой папке, не уровнем глубже. Плитка появляется в Music, когда карта
  прочитана; перезапуск обычно не нужен.

УПРАВЛЕНИЕ
  Тап по центру вила          выбор
  Вращение вила               прокрутка списка; громкость на Now Playing
  Тап по верху вила           MENU (назад)
  Тап влево / вправо          предыдущий / следующий трек
  Тап по низу вила            играть / пауза
  Тап по LCD                  выход из аддона

НАСТРОЙКИ
  В главном меню есть пункт Settings с двумя настройками; чтобы изменить
  подсвеченную, коснитесь центра колеса. Хранятся в Addons/ipod/settings.ini.
    Theme: System / Dark / Light  - System следует теме плеера
                                    (Настройки > Оформление); Dark и Light
                                    перекрывают её. LCD перерисовывается сразу.
    Wheel: Slow / Normal / Fast   - насколько далеко один оборот колеса
                                    прокручивает список и меняет громкость.

ФАЙЛЫ
  Один файл: Addons/ipod/settings.ini — тема и скорость колеса. Кэша нет;
  библиотека — самого плеера.

ПОДРОБНАЯ ИНСТРУКЦИЯ
  docs/SETUP.md в репозитории аддонов.

ЛИЦЕНЗИЯ
  GPL-3.0, как и у плеера. Страница взята из Rage-os, GPL-3.0.
