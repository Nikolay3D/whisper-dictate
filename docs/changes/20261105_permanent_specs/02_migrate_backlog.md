# 02. Перенести backlog и убрать старые копии specs

## Предусловия

- Принятые и закоммиченные зависимости: шаг 01, `32aa662`.
- Новая сессия субагента.
- Прочитать `AGENTS.md`, `docs/00_spec_rules.md`, `docs/01_index.md`, `docs/03_security.md`, индекс и контракт этой фичи, этот шаг, review шага 01 и профильные документы `docs/04_recognizer.md`–`docs/08_changelog.md`.
- Окружение: локальный репозиторий; runtime не нужен.

## Разрешённые изменения

- `README.md`, `docs/01_index.md`, `docs/02_documentation_structure.md`, `docs/08_changelog.md`.
- `docs/changes/20261105_transcribe_file/00_index.md`, `01_contract.md`.
- Удаление источников, содержание которых уже перенесено: `specs/README.md`, `specs/resident-model/SPEC.md`, `specs/speech-pauses/SPEC.md`, `specs/tray-microphone/SPEC.md`, `specs/transcribe-file/SPEC.md`.
- `docs/changes/20261105_permanent_specs/reports/02_attempt_01.md`.

## Действия

1. Перенести предложение «Распознать файл» в `docs/changes/20261105_transcribe_file/` как draft: создать индекс и контракт, сохранить его подробные требования, обновить ссылки на постоянные docs и явно указать, что функция не реализована. Не включать её в текущие факты приложения.
2. Обновить корневой README и постоянный индекс/карту владельцев: ссылки на `docs/`, backlog в `docs/changes/`, legacy `kit/` отдельно.
3. Сверить `specs/README.md` и три исходных спеки с постоянными владельцами. После подтверждения, что содержание и open checks перенесены, удалить старые copies `specs/`; исходную file-transcription спека сохранить в новом draft-контракте.
4. Проверить ссылки/placeholders и создать fixed attempt.

## Не делать

- Не выполнять Git-команды и не менять исходники, установку или runtime-настройки.
- Не реализовывать распознавание произвольного файла и не менять пользовательские данные.
- Не помечать draft `transcribe-file` как ready/accepted и не убирать его открытые acceptance criteria.
- Не удалять reports этой фичи или иные исторические документы.

## Приёмка

- DOC-3: реализованные контракты представлены в `docs/04`–`docs/06`; `docs/changes/20261105_transcribe_file/` сохраняет нереализованную функцию как draft.
- `specs/` больше не является владельцем требований и не содержит дублирующих/устаревших копий.
- README, permanent index, documentation map и changelog ссылаются на существующие пути.

## Проверки

| Команда / Read / Glob | Workdir / окружение | Ожидается | Побочные эффекты / разрешение |
| --- | --- | --- | --- |
| Read исходные `specs/*` и целевые `docs/04`–`docs/06`, новый transcribe-file contract и индекс | Корень репозитория | Уникальные требования и открытые проверки сохранены; backlog не принят как реализация | Без мутаций |
| Python-проверка относительных Markdown-ссылок и placeholders по `README.md`, `docs/**/*.md` | Корень репозитория | Внутренние ссылки разрешаются; исполняемые docs без placeholders | Без мутаций |
| Read `README.md`, `docs/01_index.md`, `docs/02_documentation_structure.md`, `docs/08_changelog.md` | Корень репозитория | Устаревший `specs/` path заменён постоянными путями | Без мутаций |

## Отчёт

- Fixed-путь: `docs/changes/20261105_permanent_specs/reports/02_attempt_01.md`.
- Формат: `docs/00_spec_rules.md`, раздел «Fixed-отчёт попытки».
- Сохранить попытку до ответа; вернуть файл дословно.
