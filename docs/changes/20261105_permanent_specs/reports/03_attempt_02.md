STEP: 03
ATTEMPT: 02
STATUS: DONE
SUMMARY: Синхронизированы инструкции установки с условным копированием daemon/autostart; итоговая документационная сверка завершена.
CHANGED_FILES:
- AGENTS.md: заменено устаревшее TODO точным условием установки daemon через kit.
- README.md: указано, что для установки daemon/autostart заранее требуется собранный бинарник; при его отсутствии установщик пропускает шаг.
- docs/07_quality_register.md: R-6 уточнён как фактический риск условной установки и различия kit/daemon.
- docs/changes/20261105_permanent_specs/reports/03_attempt_02.md: сохранён fixed attempt retry.
CHECKS:
- Read `AGENTS.md`, `README.md`, `kit/install.sh`, `docs/00_spec_rules.md`–`docs/08_changelog.md`, migration index/contract/step/reviews, draft index/contract; PASS; фактическое условие installer и владельцы документации сверены.
- Python-проверка относительных Markdown-ссылок/placeholders в `README.md`, `AGENTS.md`, `docs/**/*.md`; PASS; 25 файлов, битых ссылок и placeholders нет.
- `find specs -maxdepth 2 -type f -print`; PASS; старых specs-файлов/каталога нет.
- `rg -n 'file-transcription|FileTranscription' src`; PASS; реализация файловой транскрибации отсутствует, упоминания находятся только в draft-контракте.
- `git diff --check`; NOT_RUN; Git-команды запрещены исполнителю согласно workflow, выполнить независимой проверкой оркестратора.
- Plasma/Wayland, resource metrics, полный recognizer lifecycle и VAD WER; NOT_RUN; перечислены в permanent quality register, не запускались в документационном шаге.
ACCEPTANCE:
- DOC-1: PASS; постоянные документы имеют версии/даты/статусы и корректные ссылки.
- DOC-2: PASS; pending runtime свойства отмечены как непроверенные, не PASS.
- DOC-3: PASS; три реализованные темы закреплены в docs, file-transcription отделён как draft, старые specs удалены после переноса.
- DOC-4: PASS; локальная документация подготовлена к commit; push не выполнялся.
DEVIATIONS: none
BLOCKER: none
REPORT: docs/changes/20261105_permanent_specs/reports/03_attempt_02.md
