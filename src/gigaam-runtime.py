"""Локальное распознавание GigaAM через двоичный канал PCM."""
import ctypes
import json
import os
import sys
from pathlib import Path


def reply(**fields):
    print(json.dumps(fields, ensure_ascii=False), flush=True)


SAMPLE_RATE = 16000
CHUNK_SECONDS = 30
NPU_FRAMES = CHUNK_SECONDS * 100


class OpenVinoSession:
    """Интерфейс run(), который использует декодер onnx-asr."""

    def __init__(self, core, path, device, cache):
        graph = core.read_model(path)
        self.pad_input = device == "NPU"
        if self.pad_input:
            graph.reshape({"audio_signal": [1, 64, NPU_FRAMES], "length": [1]})
        self.model = core.compile_model(graph, device, {"CACHE_DIR": str(cache)})
        self.request = self.model.create_infer_request()
        print(f"{path.name}: {self.model.get_property('EXECUTION_DEVICES')}", file=sys.stderr)

    def run(self, outputs, inputs):
        import numpy as np

        if self.pad_input:
            audio = inputs["audio_signal"]
            padded = np.pad(audio, ((0, 0), (0, 0), (0, NPU_FRAMES - audio.shape[2])))
            inputs = {**inputs, "audio_signal": padded}
        result = self.request.infer(inputs)
        return [result[self.model.output(name)] for name in outputs]


def load_model(model_dir, device):
    os.environ["HF_HUB_OFFLINE"] = "1"
    import onnx_asr
    import onnxruntime as ort

    options = ort.SessionOptions()
    options.intra_op_num_threads = min(4, os.cpu_count() or 1)
    args = dict(path=Path(model_dir), quantization="int8",
                providers=["CPUExecutionProvider"], sess_options=options)
    if device == "CPU":
        return onnx_asr.load_model("gigaam-v4-e2e-rnnt", **args)

    import openvino as ov
    from onnx_asr.models import gigaam

    core = ov.Core()
    if device not in core.available_devices:
        raise RuntimeError(f"OpenVINO не видит {device}. Доступны: {', '.join(core.available_devices)}")
    cache = Path.home() / ".cache/whisper-dictate/gigaam" / device.lower()
    cache.mkdir(parents=True, exist_ok=True)
    # Подменяем только создание сеансов GigaAM. Подготовка PCM и декодирование
    # остаются за onnx-asr. Версия его внутреннего интерфейса закреплена установщиком.
    create_session = gigaam.create_onnx_session

    def create_accelerated_session(path, options, **kwargs):
        if device == "NPU" and "_encoder" not in path.name:
            return create_session(path, options, **kwargs)
        graph = path.with_name(path.name.replace(".int8.", ".fp16."))
        return OpenVinoSession(core, graph, device, cache)

    gigaam.create_onnx_session = create_accelerated_session
    try:
        return onnx_asr.load_model("gigaam-v4-e2e-rnnt", **args)
    finally:
        gigaam.create_onnx_session = create_session


def serve(model_dir, device):
    import numpy as np

    # Ограничиваем длину сегмента и расход памяти на длинных записях.
    chunk_samples = CHUNK_SECONDS * SAMPLE_RATE
    model = load_model(model_dir, device)
    reply(ok=True)
    stream = sys.stdin.buffer
    for header in stream:
        size = json.loads(header)["sampleBytes"]
        if size < 0 or size % 4:
            raise ValueError("Неверный размер PCM")
        segments = []
        while size:
            count = min(size, chunk_samples * 4)
            pcm = stream.read(count)
            if len(pcm) != count:
                raise EOFError("Неполное аудио")
            samples = np.frombuffer(pcm, dtype="<f4")
            if np.any(samples):
                text = model.recognize(samples, sample_rate=SAMPLE_RATE).strip()
                if text:
                    segments.append(text)
            size -= count
        reply(ok=True, text=" ".join(segments))


if __name__ == "__main__":
    # При отмене worker дочерний процесс тоже должен завершиться.
    parent = int(sys.argv[2])
    if ctypes.CDLL(None).prctl(1, 15, 0, 0, 0) != 0 or os.getppid() != parent:
        sys.exit(1)
    try:
        serve(sys.argv[1], sys.argv[3])
    except Exception as error:
        reply(ok=False, message=str(error))
        sys.exit(1)
