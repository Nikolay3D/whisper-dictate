# AGENTS.md — руководство для агентов в этом репозитории

## Проект

`whisper-dictate` — локальная голосовая диктовка на «кнопке» для **Arch Linux / KDE Plasma (Wayland)**.
Нажал горячую клавишу → говоришь → нажал → текст в буфере обмена. Русский + английские кодовые термины.
Работает полностью офлайн.

Схема основного приложения: `whisper-hotkeyd` (глобальный ярлык через KGlobalAccel) сам
записывает WAV и управляет дочерним `whisper-hotkeyd --recognizer-worker`, который
использует системную `libwhisper`. По умолчанию контекст модели живёт только во время
одного распознавания; настройка может сохранять его в worker до выхода приложения.
`kit/whisper-dictate` остаётся независимым старым сценарием на `whisper-cli`.

## Структура

```
whisper-dictate/
├── kit/            — дистрибутивный набор (то, что раскатывается на машины)
│   ├── whisper-dictate   — главный скрипт «кнопки» (запись + распознавание + статус)
│   ├── install.sh        — установка: пакеты, директории, скрипт, звуки, модель
│   ├── uninstall.sh      — удаление
│   ├── README.md         — пользовательская инструкция
│   └── beep_*.wav        — звуки старт/стоп/ошибка
├── src/            — исходники демона
│   ├── whisper-hotkeyd.cpp  — Qt6/KF6: глобальный ярлык + оверлей записи/распознавания
│   ├── recognizer-service.{h,cpp} — асинхронный процесс и JSON-lines протокол
│   ├── recognizer-worker.{h,cpp}  — C API libwhisper, WAV PCM и Silero VAD
│   ├── resource-monitor.{h,cpp} — метрики собственных процессов через /proc
│   ├── audio-file-preparation.{h,cpp} — ffprobe/ffmpeg и план чанков файла
│   ├── file-transcription.{h,cpp} — общий worker-сеанс и атомарный UTF-8 TXT
│   ├── file-transcription-dialog.{h,cpp} — окно «Распознать аудио»
│   ├── CMakeLists.txt       — сборка demoна, цель `whisper-hotkeyd`
│   └── whisper-hotkeyd.desktop — автозапуск (копируется в ~/.config/autostart)
├── LICENSE                — MIT (собственный код)
├── THIRD_PARTY_NOTICES.md — лицензии используемых компонентов
└── README.md              — карта проекта и сборка
```

## Ключевые точки интеграции

- **Статус диктовки** хранится в `DictationController`; состояние worker отслеживается
  отдельно в `RecognizerService`. Не связывать их с pid/state-файлами старого скрипта.
- Файловая операция использует отдельное состояние `FileTranscribing` и тот же
  `RecognizerService`; результат не меняет clipboard/history/archive диктовки.
- **Ограничение записи**: `MAX_RECORD_SECONDS=${WHISPER_MAX_SECONDS:-300}` — автопрерывание записи.
- **Модель Whisper** по умолчанию: `~/.local/share/whisper/models/ggml-large-v3-turbo-q8_0.bin`.
  Демон читает выбранный путь из QSettings и использует `libwhisper`; standalone kit-script
  по-прежнему вызывает `whisper-cli` со своим фиксированным путём.
- **Silero VAD** по умолчанию: `~/.local/share/whisper/models/ggml-silero-v6.2.0.bin`;
  обработка пауз выключена, пока пользователь её не включит.

## Команды

```sh
# Сборка демона
cmake -B src/build -DCMAKE_BUILD_TYPE=Release && cmake --build src/build
ctest --test-dir src/build --output-on-failure --no-tests=error

# Развернуть себе локально
install -m755 src/build/whisper-hotkeyd "$HOME/.local/bin/"
cp kit/whisper-dictate "$HOME/.local/bin/"   # chmod +x

# Проверка синтаксиса скриптов
bash -n kit/whisper-dictate kit/install.sh kit/uninstall.sh
```

CTest содержит fake-worker/session, синтетическую подготовку аудио, файловый
pipeline и offscreen UI (`ctest --test-dir src/build --output-on-failure`). Эти
проверки не используют реальную модель и не заменяют ручную KDE/речевую приёмку.
Ручной смоук-цикл диктовки: запустить `~/.local/bin/whisper-dictate`, подождать
~1 с, запустить ещё раз (стоп/распознавание), убедиться, что в
`~/.local/share/whisper/tmp/log` появились `запись началась` → `запись остановлена, распознаю...`
→ `готово: ...` (или `ничего не распознано`), и в `tmp/state` вернулось `idle`.

## Соглашения

- Язык комментариев/сообщений: русский (UTF-8).
- Baш: `set -euo pipefail`; шум в stderr глушим `2>/dev/null` с `|| true` там, где не критично.
- C++: Qt6 + KF6, C++17; окно оверлея frameless + WindowStaysOnTopHint.
- Без новых зависимостей сверх уже используемых (whisper-cpp, ggml, wl-clipboard, ffmpeg, parec,
  Qt6, KF6 GlobalAccel). Добавление — только по явному запросу.
- Изменение путей standalone-скрипта синхронно в `kit/whisper-dictate` и установленной копии;
  настройки основного демона хранятся в QSettings.
- Кит и установленная копия должны совпадать: после правок `kit/whisper-dictate` → `cp` в `~/.local/bin/`.
- Логи/сообщения пользователю — краткие и понятные, состояние показывается и звуком, и уведомлением KDE.

## Git

- ASCII-инциденты: названия коммитов по-русски короткие и по делу.
- Автор: `-c user.name=nikolay -c user.email=nikolay@local` (глобально в системе не настроено).
- Remote origin: `git@github.com:Nikolay3D/whisper-dictate.git` (SSH; публичный ключ id_ed25519 уже зарегистрирован).
- Не коммитить ранее явного запроса.

## Известные ограничения / TODO

- «Поверх всех окон» — для обычных окон KWin; поверх полноэкранных игр с исключительным захватом
  не работает (нужен wlr-layer-shell).
- Автовставка через портал KDE отправляет Ctrl+V в окно с текущим фокусом.
  В приложениях с другими сочетаниями используйте режим «Только в буфер обмена».
- `kit/install.sh` ставит `whisper-hotkeyd` и регистрирует его в автозапуске, только если уже существует собранный `../src/build/whisper-hotkeyd`; без него установка пропускает демон, оставляя отдельный kit-сценарий на `whisper-cli`.
