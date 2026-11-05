# Демон Whisper Dictation

`whisper-hotkeyd` регистрирует глобальную клавишу, записывает WAV через `parec` и
`ffmpeg`, сохраняет оригинал в архиве и обрабатывает текст через дочерний режим
`whisper-hotkeyd --recognizer-worker`. Общий C API `libwhisper` используется для
загрузки модели, прогрева и диктовки. Worker общается с демоном по UTF-8 JSON-lines
через stdin/stdout; диагностика библиотеки остаётся в stderr.
Монитор ресурсов читает `/proc` в отдельном потоке и включает демон, worker,
процессы записи и их потомков.

Настройка «Постоянно держать модель в памяти» выключена по умолчанию. При включении
контекст Whisper и, если выбрана обработка пауз, Silero VAD загружаются при старте
или применении настроек и остаются в worker до выключения настройки/выхода.
При выключенной настройке контексты живут только на время одного распознавания.
Микрофон включается только на время записи.

## Сборка и установка

Зависимости сборки: Qt 6 Widgets, KF6 GlobalAccel, whisper.cpp development files.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
install -m755 build/whisper-hotkeyd "$HOME/.local/bin/"
```

Запуск `whisper-hotkeyd --recognizer-worker` предназначен только для дочернего
процесса демона. Настройки находятся в QSettings `whisper-dictate/whisper-hotkeyd`.
Подробности протокола, состояний и жизненного цикла — в
[`specs/resident-model/SPEC.md`](../specs/resident-model/SPEC.md).
