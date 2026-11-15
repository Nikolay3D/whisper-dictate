"""Необязательный OpenVINO GenAI backend. Модели и пакеты сам не скачивает."""

import argparse
import array
import ctypes
import ctypes.util
import json
import os
from pathlib import Path
import signal
import sys

PROTOCOL = sys.stdout


def emit(value):
    print(json.dumps(value, ensure_ascii=False), file=PROTOCOL, flush=True)


def model_issues(path):
    root = Path(path)
    if not path or not root.is_dir():
        return ["Не выбрана папка модели OpenVINO Whisper: GGML .bin сюда не подходит.\n"
                "Скачайте готовую мультиязычную модель, Python для этого не нужен:\n"
                "  whisper-npu-env model\n"
                "Затем выберите папку ~/.local/share/whisper/models/whisper-large-v3-int8-ov.\n"
                "Собственную модель можно экспортировать отдельным инструментом "
                "(optimum-cli из пакета optimum-intel[openvino]) в своём окружении."]
    required = ["openvino_encoder_model.xml", "openvino_encoder_model.bin",
                "openvino_decoder_model.xml", "openvino_decoder_model.bin",
                "config.json", "generation_config.json", "preprocessor_config.json",
                "openvino_tokenizer.xml", "openvino_tokenizer.bin",
                "openvino_detokenizer.xml", "openvino_detokenizer.bin"]
    if (root / "openvino_decoder_with_past_model.xml").exists():
        required += ["openvino_decoder_with_past_model.xml", "openvino_decoder_with_past_model.bin"]
    missing = [name for name in required if not (root / name).is_file() or not os.access(root / name, os.R_OK)
               or (root / name).stat().st_size == 0]
    issues = []
    if missing:
        issues.append("Модель OpenVINO неполная или файлы недоступны: " + ", ".join(missing)
                      + ". Повторите экспорт Whisper вместе с токенизатором и выберите папку результата.")
    try:
        config = json.loads((root / "config.json").read_text())
        generation = json.loads((root / "generation_config.json").read_text())
        if config.get("model_type") != "whisper":
            issues.append("Выбранная модель не является Whisper. Экспортируйте мультиязычную модель Whisper.")
        if "<|ru|>" not in generation.get("lang_to_id", {}):
            issues.append("В модели нет русского языка. Выберите мультиязычную Whisper, без суффикса .en.")
    except (OSError, ValueError, AttributeError, TypeError) as exc:
        issues.append("Не удалось прочитать конфигурацию модели. Повторите экспорт.\n" + str(exc))
    return issues


def diagnose(model):
    issues = []
    devices = sorted(Path("/dev/accel").glob("accel*"))
    if not devices:
        issues.append("Устройство NPU /dev/accel/accel* не найдено. Проверьте наличие Intel NPU и включение в BIOS, "
                      "драйвер intel_vpu и прошивку. На Arch установите intel-npu-driver, затем перезагрузитесь.")
    elif not any(os.access(p, os.R_OK | os.W_OK) for p in devices):
        issues.append("Нет прав чтения/записи на NPU. Добавьте пользователя в группу render "
                      "(sudo usermod -aG render \"$USER\"), выйдите из сеанса и войдите снова.")
    for library in ("ze_loader", "ze_intel_npu"):
        try:
            ctypes.CDLL(ctypes.util.find_library(library) or ("lib" + library + ".so.1"))
        except OSError as exc:
            issues.append("Не загружается " + library + ". На Arch: sudo pacman -S --needed intel-npu-driver level-zero-loader intel-npu-compiler.\n" + str(exc))
    compiler_paths = [ctypes.util.find_library(name) or ("lib" + name + ".so")
                      for name in ("npu_driver_compiler", "openvino_intel_npu_compiler")]
    try:
        import openvino as ov
        import openvino_genai as genai
        if not hasattr(genai, "WhisperPipeline"):
            raise ImportError("В этой версии нет WhisperPipeline")
    except Exception as exc:
        issues.append("OpenVINO GenAI недоступен в этом интерпретаторе: " + sys.executable + "\n"
                      "Приложение запускает NPU только внутри автономного окружения "
                      "(свой Python и библиотеки). Пересоберите его:\n"
                      "  whisper-npu-env install\n"
                      "или нажмите «Подготовить окружение» в настройках NPU.\n" + str(exc))
    else:
        if getattr(ov, "__file__", None):
            compiler_paths += [str(Path(ov.__file__).parent / "libs" / name)
                               for name in ("libopenvino_intel_npu_compiler.so", "libnpu_driver_compiler.so")]
        try:
            available = ov.Core().available_devices
            if not any(name.split(".")[0] == "NPU" for name in available):
                issues.append("OpenVINO не видит NPU. Доступны: " + (", ".join(available) or "нет устройств")
                              + ". Проверьте intel-npu-driver, intel-npu-compiler, права на /dev/accel и совместимость версий драйвера/OpenVINO.")
        except Exception as exc:
            issues.append("OpenVINO установлен, но опрос устройств завершился ошибкой. Проверьте версии intel-npu-driver, intel-npu-compiler, level-zero-loader и права доступа.\n" + str(exc))
    for compiler in compiler_paths:
        try:
            ctypes.CDLL(compiler)
            break
        except OSError:
            pass
    else:
        issues.append("Не найден или не загружается компилятор NPU. На Arch: sudo pacman -S --needed intel-npu-compiler. "
                      "Если он уже установлен, проверьте совместимость его версии с OpenVINO.")
    issues.extend(model_issues(model))
    return {"ok": not issues, "message": "\n\n".join(issues) if issues else
            "NPU обнаружен, доступ разрешён, OpenVINO и файлы модели доступны. "
            "При запуске будет выполнена компиляция и пробное распознавание. Первый запуск может занять несколько минут."}


def serve(model):
    # Закрытие/отмена native worker не оставляет компиляцию NPU в фоне.
    parent = os.getppid()
    libc = ctypes.CDLL(None)
    if libc.prctl(1, signal.SIGTERM, 0, 0, 0) != 0 or os.getppid() != parent:
        raise RuntimeError("Не удалось установить контроль родительского процесса NPU")
    report = diagnose(model)
    if not report["ok"]:
        emit(report)
        return 1
    try:
        import openvino_genai as genai
        cache = Path.home() / ".cache/whisper-dictate/npu"
        cache.mkdir(parents=True, exist_ok=True)
        pipeline = genai.WhisperPipeline(model, "NPU", CACHE_DIR=str(cache))
        config = pipeline.get_generation_config()
        config.language = "<|ru|>"
        config.task = "transcribe"
        # initial_prompt/hotwords не поддерживаются статическим NPU pipeline.
        pipeline.generate([0.0] * 16000, config)
    except Exception as exc:
        emit({"ok": False, "message": "NPU не смог загрузить или выполнить модель. Проверьте совместимость модели, "
              "версий OpenVINO и intel-npu-driver/intel-npu-compiler. Попробуйте мультиязычную whisper-small. "
              "Для продолжения работы можно выбрать GPU в настройках.\n" + str(exc)})
        return 1
    emit({"ok": True})
    for line in sys.stdin.buffer:
        try:
            request = json.loads(line)
            size = request["sampleBytes"]
            if not isinstance(size, int) or size < 0 or size % 4:
                raise ValueError("Неверный размер float PCM")
            pcm = sys.stdin.buffer.read(size)
            if len(pcm) != size:
                raise ValueError("Передача аудио прервалась")
            samples = array.array("f")
            samples.frombytes(pcm)
            result = pipeline.generate(samples, config)
            emit({"ok": True, "text": "\n".join(result.texts)})
        except Exception as exc:
            emit({"ok": False, "message": "Ошибка распознавания на NPU. Проверьте драйвер и модель или выберите GPU.\n" + str(exc)})
            return 1
    return 0


def main():
    global PROTOCOL
    parser = argparse.ArgumentParser()
    parser.add_argument("--model", default="")
    parser.add_argument("--serve", action="store_true")
    args = parser.parse_args()
    # Нативные библиотеки иногда пишут в stdout: протокол использует отдельный fd.
    protocol = os.dup(sys.stdout.fileno())
    os.dup2(sys.stderr.fileno(), sys.stdout.fileno())
    PROTOCOL = os.fdopen(protocol, "w", buffering=1, encoding="utf-8")
    sys.stdout = sys.stderr
    if args.serve:
        return serve(args.model)
    report = diagnose(args.model)
    emit(report)
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
