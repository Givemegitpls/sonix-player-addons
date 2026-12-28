Arcade (Ribbon Arcade) - an addon for the Sonix Player (TempoTec V3 Analog)

WHAT THIS IS
  The Arcade hub and six games taken from the Ribbon-UI fork: Block Mosaic,
  Breakwater, Tower Blast, Prism, Ribbon Drop and Ribbon Word. The hub has a
  direct card for Ribbon Word and two-column cards for the other five games.
  The fork's 2048 card and its links to Flappy Bird and Gearboy are not part
  of this addon (2048 is already its own addon; the other two are separate
  pages in the player).

HOW TO PLAY
  Open the Arcade tile in More, pick a game, and use the back chevron to
  return to the hub or to leave the addon. Each game has its own title card,
  pause button and sound toggle. Scores, medals and saved runs are kept on the
  card; the sound switch lives in the same settings file.

SETTINGS AND DATA
  Addons/arcade/settings.ini holds the addon's own settings and game records
  (best scores, saved runs, Ribbon Word daily/practice state), written through
  the shared common/store helper. Nothing is written to the player's own
  configuration.

  The RGB565 scenery and title artwork travel beside the addon:
    assets/arcade/*.rgb565   scenery loaded at run time by each game
    assets/icons/*.png       Ribbon-UI atelier PNGs (the card icons compiled
                             into addon.so are generated from these by
                             tools/gen_icons.py)
    icon.png                 the More-page tile, copied unchanged from the
                             fork's atelier-games.png

FILES
  addon.json, addon.so, icon.png, README.txt, NOTICE.md, assets/, tools/

SOURCE
  Arcade hub and games: Drane22/Ribbon-UI, branch main, commit
  8924aee684 (https://github.com/Drane22/Ribbon-UI), files under
  sonix-player/src/gui/arcade/ (arcade_fb.*, arcade_scene.*, arcade_sfx.*,
  arcade_shell.*, gameshub.*, game_blockmosaic.c, game_breakwater.c,
  game_towerblast.c, game_prism.*, game_ribbondrop.*, game_word.* and
  word_guesses.inc) and sonix-player/assets/arcade/*.rgb565,
  sonix-player/assets/icons/atelier-*.png. License: GPL-3.0, the same as
  this repository; see NOTICE.md.

  Changes made for this addon:
  - tr() strings replaced with plain English literals / a local lookup table
    (addons have no translation table);
  - player config_get/config_set/config_save replaced by common/store in
    <card>/Addons/arcade/settings.ini (Ribbon Word's small counters are packed
    into one value to fit the store's key limit);
  - fonts mapped to the faces the player exports (20/24 non-bold for the old
    bold faces, 26 for 28, 36_bold for 32);
  - player-internal Ribbon icons replaced by generated C image descriptors
    from the fork's atelier PNGs; Ribbon wallpapers and non-exported music
    envelope helpers removed;
  - scenery.S .incbin replaced by runtime loading of assets/arcade/*.rgb565;
    Breakwater loads its reef painting on open like the other games;
  - logical-panel games (Prism, Tower Blast) render in their 480-wide design
    space and are scaled to the 320x480 panel by the addon framebuffer (as are
    the compact 240x400 games); layout uses SC() and the generated 56 px card
    icons follow the panel scale;
  - wrapped as an addon: addon.c creates the hub in init(), registers every
    screen with sonix_addon_own_screen(), and stop() joins the SFX mixer thread,
    deletes timers, frees framebuffers/caches and resets static state;
  - 2048, Flappy Bird and Gearboy links removed from the hub.

  The addon is GPL-3.0. Ribbon-UI artwork and code remain the work of its
  authors; this addon is not associated with them.

Аркада (Ribbon Arcade) - аддон для Sonix Player (TempoTec V3 Analog)

ЧТО ЭТО
  Хаб Arcade и шесть игр из форка Ribbon-UI: Block Mosaic, Breakwater, Tower
  Blast, Prism, Ribbon Drop и Ribbon Word. В хабе есть отдельная карточка
  Ribbon Word и двухколоночные карточки остальных пяти игр. Карточка 2048 и
  ссылки на Flappy Bird и Gearboy из форка в аддон не перенесены (2048 уже
  является отдельным аддоном, а две другие игры — отдельные страницы плеера).

КАК ИГРАТЬ
  Откройте плитку Arcade в разделе «Ещё», выберите игру, а шевроном «назад»
  вернитесь в хаб или выйдите из аддона. У каждой игры есть свой титульный
  экран, кнопка паузы и переключатель звука. Рекорды, медали и сохранённые
  партии хранятся на карте; переключатель звука лежит в том же файле
  настроек.

НАСТРОЙКИ И ДАННЫЕ
  В Addons/arcade/settings.ini хранятся собственные настройки аддона и записи
  игр (лучшие результаты, сохранённые партии, состояние Ribbon Word), файл
  пишется через общий помощник common/store. В настройки самого плеера ничего
  не записывается.

  Фоны RGB565 и графика заголовков лежат рядом с аддоном:
    assets/arcade/*.rgb565   фоны, загружаемые играми во время работы
    assets/icons/*.png       PNG-иконки atelier из Ribbon-UI (иконки карточек,
                             вкомпилированные в addon.so, создаются из них
                             скриптом tools/gen_icons.py)
    icon.png                 плитка раздела «Ещё», скопированная без
                             изменений из atelier-games.png форка

ФАЙЛЫ
  addon.json, addon.so, icon.png, README.txt, NOTICE.md, assets/, tools/

ИСТОЧНИК
  Хаб Arcade и игры: Drane22/Ribbon-UI, ветка main, коммит 8924aee684
  (https://github.com/Drane22/Ribbon-UI), файлы в
  sonix-player/src/gui/arcade/ (arcade_fb.*, arcade_scene.*, arcade_sfx.*,
  arcade_shell.*, gameshub.*, game_blockmosaic.c, game_breakwater.c,
  game_towerblast.c, game_prism.*, game_ribbondrop.*, game_word.* и
  word_guesses.inc), а также sonix-player/assets/arcade/*.rgb565 и
  sonix-player/assets/icons/atelier-*.png. Лицензия: GPL-3.0, как и у этого
  репозитория; см. NOTICE.md.

  Что изменено для аддона:
  - строки tr() заменены обычными английскими литералами и локальной
    таблицей (в аддонах нет таблицы переводов);
  - config_get/config_set/config_save заменены на common/store в
    <card>/Addons/arcade/settings.ini (мелкие счётчики Ribbon Word упакованы
    в одно значение, чтобы уложиться в лимит ключей хранилища);
  - шрифты сопоставлены экспортируемым плеером (20/24 обычные вместо старых
    жирных, 26 вместо 28, 36_bold вместо 32);
  - внутренние иконки Ribbon заменены сгенерированными C-описателями из
    atelier PNG форка; обои Ribbon и неэкспортируемые помощники музыкальной
    огибающей убраны;
  - scenery.S .incbin заменён загрузкой assets/arcade/*.rgb565 во время
    работы; Breakwater загружает свой фон-риф при открытии, как и остальные
    игры;
  - игры с логическим полотном 480 (Prism, Tower Blast) рисуют в дизайнерских
    координатах и масштабируются буфером аддона под панель 320x480 (как и
    компактные игры 240x400); разметка использует SC(), а сгенерированные
    иконки 56 px масштабируются вместе с панелью;
  - оформлено как аддон: addon.c создаёт хаб в init(), регистрирует все экраны
    через sonix_addon_own_screen(), а stop() завершает поток SFX-микшера,
    удаляет таймеры, освобождает буферы/кэши и сбрасывает статическое
    состояние;
  - ссылки на 2048, Flappy Bird и Gearboy убраны из хаба.

  Аддон распространяется под GPL-3.0. Код и графика Ribbon-UI остаются
  работой её авторов; этот аддон с ними не связан.
