import importlib.util
import io
import json
from pathlib import Path
import sys
import tempfile
import types
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("npu_runtime", Path(__file__).parents[1] / "npu-runtime.py")
npu = importlib.util.module_from_spec(spec)
spec.loader.exec_module(npu)


class RuntimeTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.model = Path(self.temp.name)
        for name in ("encoder_model", "decoder_model", "tokenizer", "detokenizer"):
            for suffix in ("xml", "bin"):
                (self.model / f"openvino_{name}.{suffix}").write_text("fixture")
        (self.model / "config.json").write_text(json.dumps({"model_type": "whisper"}))
        (self.model / "generation_config.json").write_text(json.dumps({"lang_to_id": {"<|ru|>": 1}}))
        (self.model / "preprocessor_config.json").write_text("{}")

    def test_stateful_model_without_past_is_accepted(self):
        self.assertEqual(npu.model_issues(str(self.model)), [])

    def test_partial_model(self):
        (self.model / "openvino_encoder_model.bin").unlink()
        self.assertIn("openvino_encoder_model.bin", "\n".join(npu.model_issues(str(self.model))))

    def test_english_only_model(self):
        (self.model / "generation_config.json").write_text('{"lang_to_id":{"<|en|>":1}}')
        self.assertIn("русского", "\n".join(npu.model_issues(str(self.model))))

    def test_bad_configuration(self):
        (self.model / "config.json").write_text("invalid")
        self.assertIn("конфигурацию", "\n".join(npu.model_issues(str(self.model))))

    def test_all_missing_prerequisites_are_reported(self):
        with patch.object(npu.Path, "glob", return_value=[]), patch.object(npu.ctypes, "CDLL", side_effect=OSError("missing")), \
             patch.dict(sys.modules, {"openvino": None, "openvino_genai": None}):
            report = npu.diagnose("/nonexistent")
        self.assertFalse(report["ok"])
        for expected in ("/dev/accel", "ze_loader", "ze_intel_npu", "OpenVINO GenAI", "GGML", "whisper-npu-env"):
            self.assertIn(expected, report["message"])

    def test_permission_error(self):
        ov = types.SimpleNamespace(Core=lambda: types.SimpleNamespace(available_devices=["NPU"]))
        genai = types.SimpleNamespace(WhisperPipeline=object)
        with patch.object(npu.Path, "glob", return_value=[Path("/dev/accel/accel0")]), \
             patch.object(npu.os, "access", side_effect=lambda p, mode: mode != (npu.os.R_OK | npu.os.W_OK)), \
             patch.object(npu.ctypes, "CDLL"), patch.dict(sys.modules, {"openvino": ov, "openvino_genai": genai}):
            report = npu.diagnose(str(self.model))
        self.assertFalse(report["ok"])
        self.assertIn("render", report["message"])

    def test_ready_prerequisites(self):
        ov = types.SimpleNamespace(Core=lambda: types.SimpleNamespace(available_devices=["CPU", "NPU.0"]))
        genai = types.SimpleNamespace(WhisperPipeline=object)
        with patch.object(npu.Path, "glob", return_value=[Path("/dev/accel/accel0")]), \
             patch.object(npu.os, "access", return_value=True), patch.object(npu.ctypes, "CDLL"), \
             patch.dict(sys.modules, {"openvino": ov, "openvino_genai": genai}):
            report = npu.diagnose(str(self.model))
        self.assertTrue(report["ok"], report["message"])

    def test_openvino_device_error_is_not_reported_as_missing_package(self):
        ov = types.SimpleNamespace(Core=lambda: (_ for _ in ()).throw(RuntimeError("driver mismatch")))
        genai = types.SimpleNamespace(WhisperPipeline=object)
        with patch.object(npu.Path, "glob", return_value=[Path("/dev/accel/accel0")]), \
             patch.object(npu.os, "access", return_value=True), patch.object(npu.ctypes, "CDLL"), \
             patch.dict(sys.modules, {"openvino": ov, "openvino_genai": genai}):
            report = npu.diagnose(str(self.model))
        self.assertIn("опрос устройств", report["message"])
        self.assertNotIn("pip install", report["message"])

    def test_compile_failure_is_actionable(self):
        def fail(*args, **kwargs):
            raise RuntimeError("unsupported model")
        genai = types.SimpleNamespace(WhisperPipeline=fail)
        output = io.StringIO()
        with patch.object(npu, "diagnose", return_value={"ok": True}), patch.object(npu.ctypes, "CDLL", return_value=types.SimpleNamespace(prctl=lambda *args: 0)), \
             patch.object(npu, "PROTOCOL", output), patch.dict(sys.modules, {"openvino_genai": genai}):
            # Тестируем стадию компиляции отдельно от аппаратной диагностики.
            self.assertEqual(npu.serve(str(self.model)), 1)
        self.assertIn("unsupported model", json.loads(output.getvalue())["message"])


if __name__ == "__main__":
    unittest.main()
