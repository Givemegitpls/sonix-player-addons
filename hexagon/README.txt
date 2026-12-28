Hexagon - an addon for the Sonix Player (TempoTec V3 Analog)

WHAT THIS IS
  An endless arcade game in the style of Super Hexagon: a small triangle orbits
  the centre of a dark arena while ring-shaped hexagonal walls close in on it.
  Every wall has one open side; turn the triangle to the gap and let the wall
  pass. The walls speed up and the world turns faster the longer you survive.
  Score is survival time in tenths of a second; the best score is kept in
  Addons/hexagon/settings.ini.

  The page is laid out in landscape and drawn turned a quarter turn on the
  portrait panel: hold the player sideways to play. Music comes from the card
  (see MUSIC below). Original code written for this repository; no code or
  assets from Terry Cavanagh's Super Hexagon are used.

INSTALL
  These files belong in <card>/Addons/hexagon/. The tile appears in More.

CONTROLS
  Tap the top/bottom half        turn left/right (the two physical ends are
  of the screen                  the logical left and right sides in landscape)
  Hold a half                    turn continuously; a short tap turns 30°
  Tap the status card            start / resume / play again
  Corner buttons                 music on/off (note) and pause/resume

MUSIC
  Music picks up at once when the game opens (a paused player track is
  replaced; a track already playing is left alone until it ends). It looks for
  audio files in Addons/hexagon/music/ first, then picks a random track from
  the player's library index (the card's Music folder); the note button toggles
  Hexagon's own music (kept in settings.ini, default on). A track that ends is
  followed by another.

DIFFICULTY AND THE MUSIC
  Mechanics follow Open Hexagon (AFL-3.0), tuned easier for this panel: the
  walls keep fixed sides while only the background spins; wall speed, the
  spacing between walls and the background spin step up every 20 seconds (the
  spin reverses direction each time). On every beat the player's orbit briefly
  moves outward by 22% and decays (beatPulse in Open Hexagon), making the next
  wall arrive sooner. BPM is read from the track's own tag (Vorbis BPM/TEMPO,
  ID3 TBPM); without a tag, or when leaving someone else's track playing, it
  falls back to `bpm` in settings.ini (default 140).

FILES
  Addons/hexagon/settings.ini    best score, music on/off, bpm fallback

FULL INSTRUCTIONS
  docs/SETUP.md in the addons repository.

LICENCE
  GPL-3.0, the same as the repository.

Гексагон - аддон для Sonix Player (TempoTec V3 Analog)

ЧТО ЭТО
  Бесконечная аркада в духе Super Hexagon: маленький треугольник вращается по
  орбите вокруг центра тёмной арены, а кольцевые шестиугольные стены с шестью
  сегментами надвигаются на него. В каждой стене один сегмент отсутствует;
  поверните треугольник к проёму и пропустите стену. Чем дольше вы держитесь,
  тем быстрее движутся стены и вращается мир. Счёт — время выживания в десятых
  долях секунды; лучший результат в Addons/hexagon/settings.ini.

  Страница свёрстана горизонтально и нарисована повёрнутой на четверть оборота
  на вертикальном экране: держите плеер боком. Музыка берётся с карты (см.
  МУЗЫКА). Оригинальный код для этого репозитория; код и ресурсы из Super
  Hexagon Терри Кавана не используются.

УСТАНОВКА
  Эти файлы кладутся в <card>/Addons/hexagon/. Плитка появляется в More.

УПРАВЛЕНИЕ
  Тап по верхней/нижней половине   поворот влево/вправо (это логические
  экрана                           левая и правая стороны в горизонтали)
  Удержание половины               непрерывный поворот; короткий тап — 30°
  Тап по карточке статуса          старт / продолжить / заново
  Кнопки в углу                    музыка вкл/выкл (нотка), пауза/продолжить

МУЗЫКА
  Музыка запускается сразу при открытии игры (стоящий на паузе трек плеера
  заменяется; уже играющий трек не трогается и подхватывается после его
  окончания). Сначала ищутся файлы в Addons/hexagon/music/, затем случайный
  трек из индекса библиотеки плеера (папка Music на карте); кнопка-нотка
  включает/выключает собственную музыку (settings.ini, по умолчанию включена).
  После окончания трека запускается следующий.

СЛОЖНОСТЬ И МУЗЫКА
  Механика взята из Open Hexagon (AFL-3.0), но облегчена под эту панель: стены
  не вращаются, крутится только фон; скорость стен, интервал между ними и
  вращение фона растут каждые 20 секунд (направление фона меняется каждый
  раз). На каждый бит орбита игрока ненадолго отъезжает наружу на 22% и
  возвращается (beatPulse в Open Hexagon), и стена приходит раньше. BPM
  читается из тега трека (Vorbis BPM/TEMPO, ID3 TBPM); без тега или при чужом
  играющем треке берётся `bpm` из settings.ini (по умолчанию 140).

ФАЙЛЫ
  Addons/hexagon/settings.ini    лучший результат, музыка вкл/выкл, bpm-фолбэк

ПОДРОБНАЯ ИНСТРУКЦИЯ
  docs/SETUP.md в репозитории аддонов.

ЛИЦЕНЗИЯ
  GPL-3.0, как и репозиторий.
