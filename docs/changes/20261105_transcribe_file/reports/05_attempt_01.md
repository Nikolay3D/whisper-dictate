STEP: 05
ATTEMPT: 01
STATUS: DONE
SUMMARY: Добавлены окно «Распознать аудио», интеграция с треем/контроллером, резервирование вложенных выборов, отдельное состояние, отложенные настройки и отмена с ожиданием остановки worker.
CHANGED_FILES:
- src/file-transcription-dialog.h/.cpp: немодальный диалог, выбор исходника, назначение TXT, старт, прогресс, отмена и закрытие
- src/whisper-hotkeyd.cpp: tray action, controller gate, FileTranscribing, отдельный route результата, сигналы стадий/process roots и завершение при выходе
- src/file-transcription.h/.cpp: сигнал принятия файла, стадия распознавания и ограничение частоты progress согласно уточнённому scope
- src/audio-file-preparation.h/.cpp: сигнал успешной проверки и запись stderr ошибки процесса
- src/tests/file-dialog-test.cpp: поля, автоматическое имя, доступность, подписи и закрытие активного окна
- src/CMakeLists.txt: UI target и CTest file-dialog
CHECKS:
- cmake -S src -B src/build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON; корень repo; PASS; configure
- cmake --build src/build; корень repo; PASS; Release build без новых предупреждений
- QT_QPA_PLATFORM=offscreen ctest --test-dir src/build -R '^file-dialog$' --output-on-failure --no-tests=error; корень repo; PASS; 1/1
- ctest --test-dir src/build --output-on-failure --no-tests=error; корень repo; PASS; 4/4
- bash -n kit/whisper-dictate kit/install.sh kit/uninstall.sh; корень repo; PASS
- Read src/whisper-hotkeyd.cpp; корень repo; PASS; file completed не попадает в readResult/finishEmpty, toggle блокируется для FileTranscribing/fileSelectionActive, файл не использует лимит записи
ACCEPTANCE:
- Единое окно, отдельный старт, автоимя `лекция.part1.txt`, доступность и отмена закрытием: PASS; Qt offscreen harness
- Резервирование controller при nested dialogs и отложенное применение settings: PASS; статическая проверка controller state transitions; полный controller harness отсутствует
- KDE native chooser, визуальная читаемость, синий tray в Wayland session: NOT_RUN; GUI runtime не запускался
- Реальная речь/модель и оба keep-режима в GUI: NOT_RUN; специальный fixture отсутствует
DEVIATIONS: Scope шага расширен заранее commit `c68055e` для интеграционных сигналов pipeline.
BLOCKER: none для автоматической части; ручная Plasma/real-speech приёмка остаётся шагу 06.
REPORT: docs/changes/20261105_transcribe_file/reports/05_attempt_01.md
