STEP: 05
DECISION: ACCEPTED
EVIDENCE:
- Изменённые файлы соответствуют уточнённому scope шага 05.
- Release build и все четыре CTest прошли; offscreen UI test проверяет подписи, вычисление TXT, запрет запуска при недоступности и отмену закрытием.
- Результат FileTranscription отделён от диктовки: общий completed handler игнорирует состояние FileTranscribing; файловый путь не вызывает readResult/finishEmpty.
- Контроллер проверяет занятость при резервировании и старте; toggle игнорируется во время выбора и файла. Настройки применяются после завершения.
LIMITATIONS:
- Нет полного controller-level harness и визуальной проверки native KDE dialog; эти границы записаны в attempt report и общей приёмке.
- Реальная модель и речь не проверялись.
COMMIT: accepted in this changeset; SHA recorded in 00_index.md
