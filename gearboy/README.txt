Gearboy - an addon for the Sonix Player (TempoTec V3 Analog)

INSTALL
  These files belong in <card>/Addons/gearboy/ - addon.json has to sit directly
  in that folder, not a level deeper. The tile appears in More when the card is
  read; a restart is normally not needed.

ROMS
  Games/GB     .gb ROMs
  Games/GBC    .gbc ROMs
  Games/Saves  .sav and .state1, written by the emulator
  Games/Bios   optional dmg_boot.bin, cgb_boot.bin
  The list is rebuilt every time it is opened, so new ROMs need no restart.

COVER ART
  Put a picture beside a ROM as <ROM folder>/Cover Art/<rom basename>.png,
  .jpg or .jpeg (for example Games/GB/Cover Art/Tetris.png). Matching is
  case-insensitive; a ROM without a matching picture shows the generic game
  icon. Covers are decoded asynchronously in the background.

SETTINGS
  Addons/gearboy/settings.ini - palette, shader, colour correction, boot ROM,
  changed on the emulator's settings screen.

SOURCE
  Cover art support comes from CookieCaptainD/sonix-player, branch
  feat/gearboy-game-art, commit 4ca75e07881c1635537115e8bb82daaca76cec69, adapted
  for this addon: rows carry cover placeholders and load images on a worker via
  the exported cover_load_image_memory/cover_free path, with thread and cover
  cleanup on screen unload and in stop().

FULL INSTRUCTIONS
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#5-gearboy

Gearboy - аддон для Sonix Player (TempoTec V3 Analog)

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/gearboy/ - addon.json должен лежать прямо
  в этой папке, не уровнем глубже. Плитка появляется в More, когда карта
  прочитана; перезапуск обычно не нужен.

ROM'Ы
  Games/GB     ROM'ы .gb
  Games/GBC    ROM'ы .gbc
  Games/Saves  .sav и .state1, пишет эмулятор
  Games/Bios   необязательные dmg_boot.bin, cgb_boot.bin
  Список пересобирается при каждом открытии, новые ROM'ы видны без перезапуска.

ОБЛОЖКИ
  Положите картинку рядом с ROM'ом: <папка ROM>/Cover Art/<имя ROM без расширения>.png,
  .jpg или .jpeg (например Games/GB/Cover Art/Tetris.png). Регистр букв не
  важен; если картинки нет, показывается общая иконка игры. Обложки
  декодируются асинхронно в фоне.

НАСТРОЙКИ
  Addons/gearboy/settings.ini - палитра, шейдер, коррекция цвета, boot ROM;
  меняются на экране настроек эмулятора.

ИСТОЧНИК
  Поддержка обложек взята из CookieCaptainD/sonix-player, ветка
  feat/gearboy-game-art, коммит 4ca75e07881c1635537115e8bb82daaca76cec69, и
  адаптирована для аддона: строки показывают заглушку и загружают картинку в
  фоновом потоке через экспортируемые cover_load_image_memory/cover_free, с
  очисткой потока и обложек при уходе с экрана и в stop().

ПОДРОБНАЯ ИНСТРУКЦИЯ
  https://github.com/Givemegitpls/sonix-player-addons/blob/main/docs/SETUP.md#5-gearboy
