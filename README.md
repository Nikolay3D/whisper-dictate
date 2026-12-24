# whisper-dictate

Локальная голосовая диктовка для Arch Linux и KDE Plasma/Wayland. Демон `whisper-hotkeyd`
сам записывает звук по глобальной клавише и передаёт WAV постоянному worker-процессу
`whisper-hotkeyd --recognizer-worker`. Worker загружает `libwhisper`, при включённой
настройке сохраняет контекст Whisper (и Silero VAD) между диктовками; иначе контекст
освобождается после задания. Звук открывается только во время записи. Аудио и текст
обрабатываются локально.

ПКМ по трею → «Распознать аудио» открывает отдельное окно для распознавания
локального файла. Рядом с исходником сохраняются два файла: обычный `.txt` и `.timed.txt` с фразами и их временем в исходном аудио;
этот сценарий использует общий worker и не меняет clipboard, историю или архив.
Ручная Plasma Wayland и реальная речевая приёмка этой функции пока не выполнена.

Блок-схема компонентов и моделей: [whisper-dictate-architecture.excalidraw](docs/whisper-dictate-architecture.excalidraw).

`kit/whisper-dictate` остаётся отдельным сценарием записи и запуска `whisper-cli`.
Настройки демона на него не распространяются.

В настройках демона сначала выберите устройство, затем модель для него.
Файлы моделей лежат в `~/.local/share/whisper/models/`. Whisper GPU/CPU
использует файлы GGML, Whisper NPU — папки OpenVINO.

Для Whisper на NPU нужны библиотеки OpenVINO GenAI в `~/.local/share/whisper/npu-native`.
«Проверить NPU» проверяет окружение и выбранную папку Whisper.
Модель можно скачать командой `whisper-npu-env model`. Подробнее — в
[быстром старте NPU](docs/11_try_npu.md) и [технической инструкции](docs/10_npu.md).

GigaAM v4 RNN-T распознаёт русский и английский в трёх режимах:

- **NPU** — энкодер FP16 через OpenVINO, декодер и объединение INT8 на CPU.
- **GPU** — все три графа FP16 через OpenVINO, требуется Intel OpenCL. OpenVINO
  использует системный драйвер или пользовательский ICD
  `~/.local/share/whisper/gigaam-gpu/icd/intel.icd`.
- **CPU** — все три графа INT8 через ONNX Runtime.

Для установки файлов GigaAM запустите `kit/whisper-gigaam-install cpu`,
`kit/whisper-gigaam-install npu` или `kit/whisper-gigaam-install gpu`.
Установщик использует `uv`, пишет веса в `~/.local/share/whisper/models/gigaam-v4-rnnt/`
и готовит отдельное окружение `~/.local/share/whisper/gigaam-runtime/`.
Длинное аудио обрабатывается отрезками до 30 секунд.

## Структура

- `kit/` — установщик, самостоятельный скрипт диктовки, звуки и инструкция.
- `src/whisper-hotkeyd.cpp` — горячая клавиша, запись, файловая операция, трей и интерфейс.
- `src/recognizer-service.{h,cpp}` — асинхронное управление worker и JSON-протокол.
- `src/audio-file-preparation.{h,cpp}` и `src/file-transcription.{h,cpp}` — проверка/чанки аудио и атомарное сохранение результата.
- `src/file-transcription-dialog.{h,cpp}` — окно файлового сценария.
- `src/recognizer-worker.{h,cpp}` — PCM WAV, Whisper и Silero VAD через C API `libwhisper`.
- `src/resource-monitor.{h,cpp}` — CPU/RAM/GPU-снимки собственных процессов для подсказки трея.
- `docs/` — постоянные требования/архитектура и активные изменения. Основные
  документы начинаются в [`docs/01_index.md`](docs/01_index.md); сценарий файла
  описан в [`docs/09_audio_transcription.md`](docs/09_audio_transcription.md).

## Сборка

Нужны Qt 6, KF6 GlobalAccel и установленный пакет `whisper-cpp` с CMake-конфигурацией
и заголовком `whisper.h`.

```sh
cmake -S src -B src/build -DCMAKE_BUILD_TYPE=Release
cmake --build src/build
ctest --test-dir src/build --output-on-failure --no-tests=error
install -m755 src/build/whisper-hotkeyd "$HOME/.local/bin/"
```

Если перед запуском установщика собран `src/build/whisper-hotkeyd`, он установит
демон и зарегистрирует автозапуск. Без готового бинарника этот шаг пропускается;
самостоятельный сценарий `kit/whisper-dictate` устанавливается отдельно.
Установщик размещает основную модель Whisper и зафиксированную модель Silero VAD
6.2.0 с проверкой SHA-256. Обработка пауз и постоянное хранение модели выключены
по умолчанию и включаются в настройках демона.

## Примечания

- Worker использует доступный GPU; при ошибке автоматически повторяет задание на CPU.
- Файлы модели не изменяются; физическое закрепление страниц в памяти не обещается.
- `kit/whisper-dictate` сохраняет прежнее поведение и может продолжать работать
  независимо от демона.
- Постоянные требования, проверки и открытые ограничения приведены в [`docs/01_index.md`](docs/01_index.md).
