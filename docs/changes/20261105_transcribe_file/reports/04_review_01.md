STEP: 04
DECISION: ACCEPTED
EVIDENCE:
- Область шага ограничена модулем pipeline, его тестом и CMake.
- Build и три зависимых CTest прошли.
- Fake worker подтвердил UTF-8 публикацию, отмену и сохранение предыдущего файла; src=dst отклоняется.
- Путь публикации повторно проверяет симлинк/каталог и hardlink на исходник; QSaveFile direct fallback отключён.
LIMITATIONS:
- Большая часть failure matrix из контракта не покрыта автоматическим harness; не объявляется PASS.
COMMIT: accepted in this changeset; SHA recorded in 00_index.md
