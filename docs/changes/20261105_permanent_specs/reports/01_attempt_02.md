STEP: 01
ATTEMPT: 02
STATUS: DONE
SUMMARY: Дополнены постоянные документы точными контрактами worker/lifecycle, ресурсных метрик tray и sample-level VAD; незапущенные acceptance criteria оставлены как pending/NOT_RUN.
CHANGED_FILES:
- docs/04_recognizer.md: добавлены поля/валидация JSON-lines, обработка WAV, decode/warmup, config snapshots, lifecycle/timeouts и pending matrix.
- docs/05_tray.md: добавлены scope и формулы CPU/RAM/GPU, правила cadence/tooltips и незапущенные визуальные/runtime критерии.
- docs/06_speech_processing.md: добавлены правила units/clipping/merge/gap stitching, примеры PCM, WER protocol и pending acceptance.
- docs/changes/20261105_permanent_specs/reports/01_attempt_02.md: сохранён fixed report retry.
CHECKS:
- Read `docs/changes/20261105_permanent_specs/reports/01_review_01.md`, предыдущий attempt, план/контракт/шаг, исходные specs и профильные правила; PASS; границы REWORK и обязательные детали учтены.
- `rg -n '\{\{[^}]+\}\}' docs/04_recognizer.md docs/05_tray.md docs/06_speech_processing.md`; PASS; совпадений нет.
- Python-проверка относительных Markdown-ссылок в изменённых документах; PASS; все локальные ссылки существуют.
- Read добавленные секции и сверка с исходными спецификациями; PASS; протокол, worker transitions/timeouts, ресурсные формулы, алгоритм VAD и критерии WER представлены.
- Plasma/Wayland визуальная проверка, сравнительный runtime lifecycle/resource test и WER на размеченном наборе; NOT_RUN; эти проверки требуют отдельной runtime приёмки и отмечены в постоянном quality register.
ACCEPTANCE:
- DOC-1: PASS; дополнения не вводят placeholders или несуществующие внутренние ссылки.
- DOC-2: PASS; перечисленные review требования и pending criteria сохранены, implementation facts и незавершённые runtime свойства разделены.
- DOC-3 (часть постоянных контрактов): PASS; документы `docs/04`–`docs/06` достаточно подробны, чтобы исходные реализованные specs можно было переносить без потери перечисленных требований.
DEVIATIONS: none
BLOCKER: none
REPORT: docs/changes/20261105_permanent_specs/reports/01_attempt_02.md
