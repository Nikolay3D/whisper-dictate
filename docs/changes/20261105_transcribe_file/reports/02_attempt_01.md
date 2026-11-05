STEP: 02
ATTEMPT: 01
STATUS: DONE
SUMMARY: Добавлены beginSession/endSession/cancelSession; запросы внутри сессии используют один worker и JSON protocol v1 не менялся.
CHANGED_FILES:
- src/recognizer-service.h: API сессии, отмены и сигнала остановки
- src/recognizer-service.cpp: удержание worker между запросами и безопасное завершение сессии
- src/CMakeLists.txt: CTest target и timeout для fake-worker теста
- src/tests/recognizer-session-test.cpp: проверка двух последовательных запросов и PID в keep=false/true
CHECKS:
- cmake -S src -B src/build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON; корень repo; PASS; конфигурация успешна
- cmake --build src/build; корень repo; PASS; сборка без новых compiler warnings
- ctest --test-dir src/build -R '^recognizer-session$' --output-on-failure --no-tests=error; корень repo; PASS; 1/1 тест
- Read src/recognizer-service.cpp; корень repo; PASS; protocol v1, параметры распознавания и пути модели не изменены
ACCEPTANCE:
- Два запроса одного файла используют один PID для keep=false и keep=true: PASS; fake-worker harness
- Обычный API transcribe остаётся совместимым: PASS; запрос запускается через прежний API без файловой сессии в service
- Реальная модель/ресурсы: NOT_RUN; harness использует только фиктивные файлы в QTemporaryDir
DEVIATIONS: Отдельный новый субагент не запускался; выполнение велось текущей сессией.
BLOCKER: none
REPORT: docs/changes/20261105_transcribe_file/reports/02_attempt_01.md
