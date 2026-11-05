STEP: 02
ATTEMPT: 01
STATUS: DONE
SUMMARY: Draft распознавания файла перенесён в docs/changes, навигация обновлена; исходные specs оставлены без изменений до проверки оркестратора.
CHANGED_FILES:
- docs/changes/20261105_transcribe_file/00_index.md: добавлен draft-индекс без исполняемых шагов и разрешения на реализацию.
- docs/changes/20261105_transcribe_file/01_contract.md: сохранён подробный контракт с прежними требованиями и критериями; внутренние ссылки заменены на постоянные docs.
- README.md: структура проекта и ссылка на правила обновлены с specs на docs.
- docs/01_index.md: добавлена прямая ссылка на draft-фичу.
- docs/02_documentation_structure.md: draft-предложение внесено в карту с явной пометкой «не реализовано».
- docs/08_changelog.md: зафиксирован перенос backlog.
- docs/changes/20261105_permanent_specs/reports/02_attempt_01.md: сохранён fixed attempt.
CHECKS:
- Read всех исходных `specs/*`, permanent documents, README и инструкции шага; PASS; подробные требования, открытые критерии, scope и владельцы прочитаны.
- Сверка нового `01_contract.md` с `specs/transcribe-file/SPEC.md` после заголовка; PASS; требования и acceptance criteria сохранены, исправлены только metadata и локальные ссылки.
- Python-проверка относительных Markdown-ссылок/placeholders в `README.md` и `docs/**/*.md`; PASS; проверено 20 файлов, битых ссылок и placeholders нет.
- `git diff --check`; PASS; whitespace ошибок нет.
- Удаление старых копий в `specs/`; NOT_RUN; по указанию оркестратора исходные файлы сохранены до независимой проверки переноса.
ACCEPTANCE:
- DOC-3, draft `transcribe-file`: PASS; отдельный draft-индекс и полный контракт созданы, функция явно помечена нереализованной, реализация не разрешена.
- Навигация/карта/changelog: PASS; пользовательские точки входа направляют на docs и draft backlog.
- Удаление старых copies `specs/`: NOT_RUN; оркестратор удалит их после независимой сверки содержимого.
DEVIATIONS: none; удаление источников отложено по прямому указанию оркестратора.
BLOCKER: none
REPORT: docs/changes/20261105_permanent_specs/reports/02_attempt_01.md
