STEP: 06
ATTEMPT: 01
STATUS: BLOCKED
SUMMARY: Постоянная документация актуализирована для реализованного файлового сценария; сборка, автоматические проверки и ссылочная проверка прошли. Общая приёмка не завершена, поскольку обязательные отдельный Plasma Wayland-сеанс и проверка специального речевого fixture с реальной моделью не запускались.
CHANGED_FILES:
- README.md: пользовательский сценарий и навигация
- src/README.md: описание модулей и ссылки
- AGENTS.md: структура, lifecycle и команды проверок
- docs/01_index.md: индекс постоянной документации
- docs/02_documentation_structure.md: владелец сценария файлового распознавания
- docs/03_security.md: границы путей, временных файлов и публикации
- docs/04_recognizer.md: состояние файловой операции и worker session
- docs/05_tray.md: пункт меню и индикация файловой операции
- docs/06_speech_processing.md: применение подготовки и chunking
- docs/07_quality_register.md: непроверенные свойства и риски
- docs/08_changelog.md: запись реализации
- docs/09_audio_transcription.md: новый постоянный документ сценария
CHECKS:
- `cmake -S src -B src/build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON && cmake --build src/build && ctest --test-dir src/build --output-on-failure --no-tests=error`; workdir repo root; PASS; Release build succeeded and all 4 CTest passed.
- `bash -n kit/whisper-dictate kit/install.sh kit/uninstall.sh`; workdir repo root; PASS; exit 0.
- Python Read/Glob checker for Markdown links in root README, src/README, and docs/**/*.md; workdir repo root; PASS; checked 29 Markdown files, no missing local targets.
- Read/Glob of permanent docs and change reports; workdir repo root; PASS; 09 has version/date/status, numbered permanent docs retain unique numbers, feature index records accepted commits and blocked acceptance.
- Separate KDE Plasma Wayland manual scenario from step specification; workdir user graphical session; NOT_RUN; no isolated safe test session was started.
- Real Whisper model recognition with a dedicated speech fixture under `/tmp`; workdir isolated local runtime; NOT_RUN; no fixture was provided or created and no user recordings were accessed.
ACCEPTANCE:
- Постоянная документация соответствует проверенной реализации и отделяет факты от ограничений: PASS; docs/09 and linked owners describe implemented behavior and explicitly mark GUI/real-speech checks NOT_RUN.
- Сборка, CTest и legacy shell syntax pass: PASS; commands and outcomes recorded above.
- Ссылки и навигация постоянных Markdown-документов согласованы: PASS; 29 files checked, no missing local links.
- Полный пользовательский сценарий в отдельном Plasma Wayland-сеансе: NOT_RUN; обязательный GUI evidence отсутствует.
- Реальное распознавание отдельного речевого fixture: NOT_RUN; обязательный model/speech evidence отсутствует.
DEVIATIONS: none
BLOCKER: Для полной приёмки нужен отдельный безопасный KDE Plasma Wayland-сеанс и специально созданный/предоставленный речевой файл в `/tmp`, проверенный реальной моделью. Не использовать пользовательские записи и не останавливать установленный daemon. После появления этих условий повторить обязательные пункты 4–5 шага 06.
REPORT: docs/changes/20261105_transcribe_file/reports/06_attempt_01.md
