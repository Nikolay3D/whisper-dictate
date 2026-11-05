STEP: 04
ATTEMPT: 01
STATUS: DONE
SUMMARY: Реализован FileTranscription: проверки путей, уникальный RUN, последовательный worker-сеанс, атомарная публикация TXT, progress, отмена и сохранение последнего commit.
CHANGED_FILES:
- src/file-transcription.h: API задания и состояния
- src/file-transcription.cpp: файловый pipeline, проверка src/dst, объединение чанков блоками, QSaveFile, cancellation
- src/tests/file-transcription-test.cpp: fake worker, UTF-8 результат, cancellation с сохранением sentinel и src=dst
- src/CMakeLists.txt: target/test pipeline
CHECKS:
- cmake -S src -B src/build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON; корень repo; PASS; configure
- cmake --build src/build; корень repo; PASS; Release build
- ctest --test-dir src/build -R '^file-transcription$' --output-on-failure --no-tests=error; корень repo; PASS; 1/1, fake worker и синтетический WAV
- ctest --test-dir src/build -R '^audio-preparation$' --output-on-failure --no-tests=error; корень repo; PASS; 1/1
- ctest --test-dir src/build -R '^recognizer-session$' --output-on-failure --no-tests=error; корень repo; PASS; 1/1
- Read src/file-transcription.cpp; корень repo; PASS; нет clipboard/history/archive, WAV/TXT чанка читаются ограниченными блоками, публикация через QSaveFile без fallback
ACCEPTANCE:
- Имена с несколькими точками и UTF-8 публикация: PASS; synthetic pipeline test
- Отмена активного decode сохраняет старый destination: PASS; fake worker уничтожается, sentinel остаётся
- src=dst отклонён: PASS; test harness
- Multi-chunk empty first/middle, полный failure matrix, hardlink/symlink и fault injection QSaveFile: NOT_RUN; не реализованы в harness
- Реальная модель/качество речи: NOT_RUN; отсутствует специальный речевой fixture
DEVIATIONS: none
BLOCKER: none
REPORT: docs/changes/20261105_transcribe_file/reports/04_attempt_01.md
