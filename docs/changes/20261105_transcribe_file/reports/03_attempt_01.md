STEP: 03
ATTEMPT: 01
STATUS: DONE
SUMMARY: Добавлен асинхронный AudioFilePreparation с ffprobe, ограниченным анализом тишины, планированием чанков и конвертацией одного PCM WAV за раз.
CHANGED_FILES:
- src/audio-file-preparation.h: API подготовки/отмены, стадии, процессы и план чанков
- src/audio-file-preparation.cpp: QProcess pipeline, таймауты, probe, анализ silence, проверка временного диска и WAV
- src/tests/audio-preparation-test.cpp: синтетический WAV, проверка реальных ffprobe/ffmpeg и граничных планов
- src/CMakeLists.txt: target и CTest audio-preparation
CHECKS:
- cmake -S src -B src/build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON; корень repo; PASS; конфигурация успешна
- cmake --build src/build; корень repo; PASS; сборка успешна
- ctest --test-dir src/build -R '^audio-preparation$' --output-on-failure --no-tests=error; корень repo; PASS; 1/1 тест с системными ffprobe/ffmpeg и временным WAV
- ctest --test-dir src/build -R '^recognizer-session$' --output-on-failure --no-tests=error; корень repo; PASS; регрессия шага 02, 1/1
- Read src/audio-file-preparation.cpp; корень repo; PASS; аргументы передаются отдельно, shell/waitFor* отсутствуют, один chunk.wav
ACCEPTANCE:
- Синтетический WAV проходит probe и конвертируется в 16 kHz mono s16le: PASS; harness проверил заголовок WAV
- План D=901, 1800 и середина тишины 650: PASS; unit assertions harness
- Сбой, timeout, отмена и late process events: NOT_RUN; отдельный fake-process matrix не добавлен
DEVIATIONS: none
BLOCKER: none
REPORT: docs/changes/20261105_transcribe_file/reports/03_attempt_01.md
