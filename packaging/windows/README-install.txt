Jeetbot для OBS Studio — установка                                  (English below)
=================================

Нужно: Windows 10 или 11 (64-бит), OBS Studio 31.1 или новее.

В релизе три файла для установки, выбери один. Четвёртый файл,
jeetbot-<версия>-windows-x64-pdb.zip, — отладочные символы для разбора сбоев; для установки
он не нужен.

1. jeetbot-<версия>-windows-x64-setup.exe — установщик, для OBS Studio, установленной
   обычным способом. Закрой OBS Studio и запусти файл. Плагин ставится в папку
   C:\ProgramData\obs-studio\plugins\jeetbot. Если установлена OBS Studio старше 31.1,
   установщик откажется и попросит обновить OBS. Повторный запуск заменяет установленную
   копию на месте.

2. jeetbot-<версия>-windows-x64.zip — то же самое без установщика. Закрой OBS Studio и
   скопируй папку jeetbot из архива в C:\ProgramData\obs-studio\plugins\ (если папки
   plugins нет, создай её). Папка ProgramData скрыта: вставь путь в адресную строку
   Проводника.

3. jeetbot-<версия>-windows-x64-portable.zip — для портативной OBS Studio: распакованной
   из архива, с файлом portable_mode.txt в её папке. Закрой OBS Studio и распакуй архив
   в папку OBS — ту, где лежат папки bin и data; на вопрос о замене файлов ответь «Да».

Внимание: OBS Studio, распакованная из архива без файла portable_mode.txt, считается
установленной: она берёт плагины из C:\ProgramData и делит настройки с установленной OBS.
Для неё подходят варианты 1 и 2, а не 3.

Потом запусти OBS Studio. Док плагина — в меню «Сервис» → «Громкость для меня (Jeetbot Volume)».
В OBS 32 и новее плагин виден как «Jeetbot Volume» в «Сервис» → «Менеджер плагинов».

В папке плагина два файла jeetbot.dll: OBS 33 загружает jeetbot\jeetbot.dll, а OBS 31.1
и 32 — jeetbot\bin\64bit\jeetbot.dll (в портативной: plugins\jeetbot и obs-plugins\64bit).
Каждая версия загружает один из них. Оставь оба: после обновления OBS плагин найдётся сам.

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
Если ты нажимал «Исправить» в доке, сначала выбери в доке «⋯» → «Вернуть как было» (или
сам выбери устройство: Настройки → Аудио → Расширенные → Устройство прослушивания). Потом:
- установщик: Параметры Windows → Приложения → «Jeetbot for OBS Studio» → Удалить.
  Удаляется только папка C:\ProgramData\obs-studio\plugins\jeetbot;
- архив: удали папку C:\ProgramData\obs-studio\plugins\jeetbot;
- портативный архив: удали в папке OBS plugins\jeetbot, data\obs-plugins\jeetbot,
  obs-plugins\64bit\jeetbot.dll, а также README-install.txt и LICENSE.txt.
Источники, которые ты слушал со своей громкостью, после удаления в наушниках молчат: включи
им мониторинг OBS («Расширенные свойства звука» → «Мониторинг аудио»). Стрим удаление
не затрагивает.


Jeetbot for OBS Studio — installation
=====================================

Requires Windows 10 or 11 (64-bit) and OBS Studio 31.1 or newer.

The release has three files to install; pick one. The fourth,
jeetbot-<version>-windows-x64-pdb.zip, holds debug symbols for reading crash reports and is
not needed to install.

1. jeetbot-<version>-windows-x64-setup.exe — setup, for an OBS Studio installed the usual
   way. Close OBS Studio and run it. The plugin goes to
   C:\ProgramData\obs-studio\plugins\jeetbot. With an OBS Studio older than 31.1 installed,
   setup stops and asks you to update OBS. Running it again replaces the installed copy in
   place.

2. jeetbot-<version>-windows-x64.zip — the same without setup. Close OBS Studio and copy
   the folder jeetbot from the zip into C:\ProgramData\obs-studio\plugins\ (create the
   plugins folder if it is missing). ProgramData is hidden: paste the path into the
   address bar of File Explorer.

3. jeetbot-<version>-windows-x64-portable.zip — for a portable OBS Studio: one unpacked
   from a zip, with a file portable_mode.txt in its folder. Close OBS Studio and unpack the
   zip into the OBS folder, the one that holds the folders bin and data; answer "Yes" when
   asked to replace files.

Note: an OBS Studio unpacked from a zip without portable_mode.txt counts as installed: it
loads plugins from C:\ProgramData and shares its settings with an installed OBS. Use 1 or
2 for it, not 3.

Then start OBS Studio. The plugin's dock is in Tools → "Volume for me (Jeetbot Volume)".
OBS 32 and newer also list the plugin as "Jeetbot Volume" in Tools → "Plugin Manager".

The plugin folder holds jeetbot.dll twice: OBS 33 loads jeetbot\jeetbot.dll, OBS 31.1 and
32 load jeetbot\bin\64bit\jeetbot.dll (portable: plugins\jeetbot and obs-plugins\64bit).
Each version loads one of them. Keep both, so the plugin is still found after an OBS
update.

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
If you pressed "Fix" in the dock, first choose "⋯" → "Undo" in the dock (or pick the
device yourself: Settings → Audio → Advanced → Monitoring Device). Then:
- setup: Windows Settings → Apps → "Jeetbot for OBS Studio" → Uninstall. It removes the
  folder C:\ProgramData\obs-studio\plugins\jeetbot and nothing else;
- zip: delete the folder C:\ProgramData\obs-studio\plugins\jeetbot;
- portable zip: in the OBS folder delete plugins\jeetbot, data\obs-plugins\jeetbot,
  obs-plugins\64bit\jeetbot.dll, and README-install.txt and LICENSE.txt.
Sources you heard at your own level are silent in your headphones afterwards: turn OBS
monitoring on for them ("Advanced Audio Properties" → "Audio Monitoring"). The stream is
not affected.
