STEP: 01
ATTEMPT: 01
STATUS: DONE
SUMMARY: Созданы постоянные правила и индекс docs, карта владельцев, профиль безопасности, документы распознавателя, tray, VAD, реестр качества и changelog. Сведения сведены из существующих specs и сверены с исходниками; непроверенные runtime-пункты оставлены явно незакрытыми.
CHANGED_FILES:
- docs/00_spec_rules.md: приняты workflow-правила для проекта без placeholders.
- docs/01_index.md: добавлены назначение и навигация по действующим документам.
- docs/02_documentation_structure.md: определены единственные владельцы фактов и источники.
- docs/03_security.md: заполнены применимые требования, решения, evidence и ограничения.
- docs/04_recognizer.md: перенесены архитектура, QSettings, lifecycle и протокол daemon-worker.
- docs/05_tray.md: перенесены состояния, цвета, пульсация, tooltip и runtime criteria.
- docs/06_speech_processing.md: описаны VAD-модель, параметры, алгоритм сокращения пауз и результаты проверок.
- docs/07_quality_register.md: сохранены открытые риски и непроверенные свойства.
- docs/08_changelog.md: записана актуализация постоянных документов.
- docs/changes/20261105_permanent_specs/reports/01_attempt_01.md: сохранён fixed attempt.
CHECKS:
- Read `AGENTS.md`, contract/step/index текущей фичи, `specs/resident-model/SPEC.md`, `specs/tray-microphone/SPEC.md`, `specs/speech-pauses/SPEC.md`; PASS; исходные требования и scope прочитаны.
- Read шаблоны `/mnt/windows-d/Work/AI/Работа над спецификациями/spec-workflow/permanent/00_spec_rules.md`–`04_document_template.md`; PASS; структура, статусы, evidence и формат attempt/review изучены.
- Read `src/recognizer-service.cpp`, `src/recognizer-service.h`, `src/recognizer-worker.cpp`, `src/recognizer-worker.h`, `src/resource-monitor.cpp`, `src/resource-monitor.h`, `src/whisper-hotkeyd.cpp`, `src/CMakeLists.txt`, `src/README.md`, `kit/install.sh`; PASS; описанные настройки, пути, процессы и VAD сверены.
- Python-сканер незаполненных `{{...}}` во всех 12 документах `docs/**/*.md`; PASS; placeholders не найдены.
- `rg -n '\{\{[^}]+\}\}' docs/00_spec_rules.md docs/01_index.md docs/02_documentation_structure.md docs/03_security.md docs/04_recognizer.md docs/05_tray.md docs/06_speech_processing.md docs/07_quality_register.md docs/08_changelog.md`; PASS; `rg` не нашёл placeholders.
- Python-проверка относительных Markdown-ссылок во всех 12 документах `docs/**/*.md`; PASS; все целевые локальные пути существуют.
- Повторная Python-проверка после записи attempt во всех 13 документах `docs/**/*.md`; PASS; placeholders и несуществующие локальные ссылки отсутствуют.
- Runtime проверки GUI, tray metrics, полного worker lifecycle и VAD quality/WER; NOT_RUN; не являются проверками документационной миграции и перечислены в реестре качества.
ACCEPTANCE:
- DOC-1: PASS; девять постоянных документов имеют version/date/status, все локальные Markdown-ссылки проверены.
- DOC-2: PASS; реализация, требования, evidence и открытые проверки различимы; нет placeholders и claims о незапущенных runtime проверках как PASS.
- DOC-3 (первая часть): PASS; три реализованные темы получили постоянных владельцев `docs/04`–`docs/06`; предложения распознавания файла и удаление прежних `specs/` оставлены для зависимого шага 02.
DEVIATIONS: none
BLOCKER: none
REPORT: docs/changes/20261105_permanent_specs/reports/01_attempt_01.md
