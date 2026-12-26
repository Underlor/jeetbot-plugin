Jeetbot для OBS Studio — установка                                  (English below)
=================================

Нужно: Windows 10 или 11 (64-бит), OBS Studio 31.1 или новее.

Внутри два плагина. Каждый работает и без другого, поставь один или оба:
- «Jeetbot Volume» (папка jeetbot) — своя громкость источников в наушниках;
- «JeetBot» (папка jeetbot-link) — отдаёт боту микрофон из OBS во время стрима, для субтитров.

В релизе три файла для установки, выбери один. Четвёртый файл,
jeetbot-<версия>-windows-x64-pdb.zip, — отладочные символы для разбора сбоев; для установки
он не нужен.

1. jeetbot-<версия>-windows-x64-setup.exe — установщик, для OBS Studio, установленной
   обычным способом. Закрой OBS Studio, запусти файл и оставь галочки у того, что нужно.
   Плагины ставятся в папки jeetbot и jeetbot-link в C:\ProgramData\obs-studio\plugins.
   Если установлена OBS Studio старше 31.1, установщик откажется и попросит обновить OBS.
   Повторный запуск заменяет установленную копию на месте и убирает плагин, с которого
   снята галочка; его настройки остаются.

2. jeetbot-<версия>-windows-x64.zip — то же самое без установщика. Закрой OBS Studio и
   скопируй папки jeetbot и jeetbot-link (или одну, если нужен один плагин) из архива в
   C:\ProgramData\obs-studio\plugins\ (если папки plugins нет, создай её). Папка
   ProgramData скрыта: вставь путь в адресную строку Проводника.

3. jeetbot-<версия>-windows-x64-portable.zip — для портативной OBS Studio: распакованной
   из архива, с файлом portable_mode.txt в её папке. Закрой OBS Studio и распакуй архив
   в папку OBS — ту, где лежат папки bin и data; на вопрос о замене файлов ответь «Да».

Внимание: OBS Studio, распакованная из архива без файла portable_mode.txt, считается
установленной: она берёт плагины из C:\ProgramData и делит настройки с установленной OBS.
Для неё подходят варианты 1 и 2, а не 3.

Потом запусти OBS Studio. Док «Громкость для меня» — в меню «Сервис» → «Громкость для меня
(Jeetbot Volume)», док «JeetBot» — в меню «Док-панели». В OBS 32 и новее оба плагина видны
в «Сервис» → «Менеджер плагинов». Чтобы связать OBS с аккаунтом, нажми в доке «JeetBot»
кнопку «Подключить» и подтверди код на открывшейся странице.

В папке каждого плагина два файла .dll: OBS 33 загружает jeetbot\jeetbot.dll, а OBS 31.1
и 32 — jeetbot\bin\64bit\jeetbot.dll (в портативной: plugins\jeetbot и obs-plugins\64bit);
с jeetbot-link так же. Каждая версия загружает один из них. Оставь оба: после обновления
OBS плагин найдётся сам.

Без цифровой подписи
--------------------
Файлы не подписаны. При запуске установщика Windows SmartScreen может написать «Система
Windows защитила ваш компьютер»: нажми «Подробнее», затем «Выполнить в любом случае».
Чтобы убедиться, что файл не изменён, сравни его SHA-256 с файлом SHA256SUMS из релиза.
В PowerShell, в папке с загрузкой:
    Get-FileHash .\jeetbot-<версия>-windows-x64-setup.exe -Algorithm SHA256
Строка Hash должна совпасть со строкой этого файла в SHA256SUMS (регистр букв не важен).

Удаление
--------
Если ты нажимал «Исправить» в доке «Громкость для меня», сначала выбери в нём «⋯» → «Вернуть
как было» (или сам выбери устройство: Настройки → Аудио → Расширенные → Устройство
прослушивания). Если подключал аккаунт, выбери в доке «JeetBot» «⋯» → «Отключить аккаунт».
Потом:
- установщик: Параметры Windows → Приложения → «Jeetbot for OBS Studio» → Удалить.
  Удаляются только папки jeetbot и jeetbot-link в C:\ProgramData\obs-studio\plugins;
- архив: удали эти же две папки;
- портативный архив: удали в папке OBS plugins\jeetbot, plugins\jeetbot-link,
  data\obs-plugins\jeetbot, data\obs-plugins\jeetbot-link, obs-plugins\64bit\jeetbot.dll,
  obs-plugins\64bit\jeetbot-link.dll, а также README-install.txt и LICENSE.txt.
Источники, которые ты слушал со своей громкостью, после удаления в наушниках молчат: включи
им мониторинг OBS («Расширенные свойства звука» → «Мониторинг аудио»). Стрим удаление
не затрагивает.


Jeetbot for OBS Studio — installation
=====================================

Requires Windows 10 or 11 (64-bit) and OBS Studio 31.1 or newer.

Two plugins are inside. Each works without the other; install one or both:
- "Jeetbot Volume" (folder jeetbot): your own level of each source in your headphones;
- "JeetBot" (folder jeetbot-link): gives the bot your microphone from OBS while you are
  live, for subtitles.

The release has three files to install; pick one. The fourth,
jeetbot-<version>-windows-x64-pdb.zip, holds debug symbols for reading crash reports and is
not needed to install.

1. jeetbot-<version>-windows-x64-setup.exe — setup, for an OBS Studio installed the usual
   way. Close OBS Studio, run it and leave ticked what you want. The plugins go to the
   folders jeetbot and jeetbot-link in C:\ProgramData\obs-studio\plugins. With an OBS
   Studio older than 31.1 installed, setup stops and asks you to update OBS. Running it
   again replaces the installed copy in place and removes a plugin you untick; its settings
   stay.

2. jeetbot-<version>-windows-x64.zip — the same without setup. Close OBS Studio and copy
   the folders jeetbot and jeetbot-link (or one of them, for one plugin) from the zip into
   C:\ProgramData\obs-studio\plugins\ (create the plugins folder if it is missing).
   ProgramData is hidden: paste the path into the address bar of File Explorer.

3. jeetbot-<version>-windows-x64-portable.zip — for a portable OBS Studio: one unpacked
   from a zip, with a file portable_mode.txt in its folder. Close OBS Studio and unpack the
   zip into the OBS folder, the one that holds the folders bin and data; answer "Yes" when
   asked to replace files.

Note: an OBS Studio unpacked from a zip without portable_mode.txt counts as installed: it
loads plugins from C:\ProgramData and shares its settings with an installed OBS. Use 1 or
2 for it, not 3.

Then start OBS Studio. The dock "Volume for me" is in Tools → "Volume for me (Jeetbot
Volume)", the dock "JeetBot" is in the Docks menu. OBS 32 and newer also list both plugins
in Tools → "Plugin Manager". To link OBS to your account, press "Connect" in the dock
"JeetBot" and confirm the code on the page that opens.

The folder of each plugin holds its .dll twice: OBS 33 loads jeetbot\jeetbot.dll, OBS 31.1
and 32 load jeetbot\bin\64bit\jeetbot.dll (portable: plugins\jeetbot and
obs-plugins\64bit); jeetbot-link is the same. Each version loads one of them. Keep both, so
the plugin is still found after an OBS update.

Unsigned files
--------------
The files are not signed. When setup starts, Windows SmartScreen may say "Windows
protected your PC": click "More info", then "Run anyway". To make sure a file is
unchanged, compare its SHA-256 with the file SHA256SUMS of the release. In PowerShell, in
the download folder:
    Get-FileHash .\jeetbot-<version>-windows-x64-setup.exe -Algorithm SHA256
The Hash must equal that file's line in SHA256SUMS (letter case does not matter).

Uninstalling
------------
If you pressed "Fix" in the dock "Volume for me", first choose "⋯" → "Undo" in it (or pick
the device yourself: Settings → Audio → Advanced → Monitoring Device). If you linked an
account, choose "⋯" → "Disconnect account" in the dock "JeetBot". Then:
- setup: Windows Settings → Apps → "Jeetbot for OBS Studio" → Uninstall. It removes the
  folders jeetbot and jeetbot-link in C:\ProgramData\obs-studio\plugins and nothing else;
- zip: delete the same two folders;
- portable zip: in the OBS folder delete plugins\jeetbot, plugins\jeetbot-link,
  data\obs-plugins\jeetbot, data\obs-plugins\jeetbot-link, obs-plugins\64bit\jeetbot.dll,
  obs-plugins\64bit\jeetbot-link.dll, and README-install.txt and LICENSE.txt.
Sources you heard at your own level are silent in your headphones afterwards: turn OBS
monitoring on for them ("Advanced Audio Properties" → "Audio Monitoring"). The stream is
not affected.
