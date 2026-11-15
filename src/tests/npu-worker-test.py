"""Проверка native worker/bridge без аппаратного NPU и большой модели."""
import json
import os
from pathlib import Path
import selectors
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import uuid
import wave

EXE = sys.argv.pop(1)
FAKE = '''
import array, ctypes, json, os, signal, sys, time
from pathlib import Path
parent=os.getppid();ctypes.CDLL(None).prctl(1,signal.SIGTERM,0,0,0)
if os.getppid()!=parent:raise SystemExit(2)
Path(os.environ["NPU_TEST_PID"]).write_text(str(os.getpid()))
print(json.dumps({"ok":True}),flush=True)
for line in sys.stdin.buffer:
    request=json.loads(line);samples=array.array("f")
    samples.frombytes(sys.stdin.buffer.read(request["sampleBytes"]))
    assert abs(samples[0]-0.5)<0.001 and abs(samples[1]+0.5)<0.001
    if os.environ.get("NPU_TEST_HOLD"):
        while True:time.sleep(1)
    print(json.dumps({"ok":True,"text":"Тест NPU"}),flush=True)
'''


class WorkerTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.env = self.root / "npu-env"
        (self.env / "bin").mkdir(parents=True)
        marker=self.env / "runtime/lib/intel64/libopenvino_genai.so"
        marker.parent.mkdir(parents=True);marker.write_text("fixture")
        self.fake = self.env / "bin" / "helper"
        self.fake.write_text("#!" + sys.executable + "\n" + FAKE)
        self.fake.chmod(0o700)
        self.wav = self.root / "input.wav"
        with wave.open(str(self.wav), "wb") as out:
            out.setnchannels(1); out.setsampwidth(2); out.setframerate(16000)
            out.writeframes(b"\x00\x40\x00\xc0" * 8000)
        self.log = tempfile.TemporaryFile()
        self.addCleanup(self.log.close)

    def start(self, env=None, hold=False):
        process_env = dict(os.environ, WHISPER_NPU_HELPER=str(self.fake), NPU_TEST_PID=str(self.root / "pid"), PYTHONDONTWRITEBYTECODE="1")
        if hold:
            process_env["NPU_TEST_HOLD"] = "1"
        self.worker = subprocess.Popen([EXE, "--recognizer-worker"], stdin=subprocess.PIPE,
                                       stdout=subprocess.PIPE, stderr=self.log, text=True, env=process_env)
        self.addCleanup(self.stop)
        self.send(dict(type="load", modelPath=str(self.root / "unused.bin"), backend="npu", vadEnabled=False,
                       vadModelPath="", npuEnv=str(env or self.env), npuModelPath=str(self.root)))

    def stop(self):
        if self.worker.poll() is None:
            self.worker.kill(); self.worker.wait(timeout=5)
        self.worker.stdin.close(); self.worker.stdout.close()

    def send(self, message):
        self.worker.stdin.write(json.dumps(dict(protocol=1, generation=1, **message)) + "\n")
        self.worker.stdin.flush()

    def receive(self):
        with selectors.DefaultSelector() as selector:
            selector.register(self.worker.stdout, selectors.EVENT_READ)
            self.assertTrue(selector.select(timeout=10), "worker не ответил")
        line = self.worker.stdout.readline()
        self.assertTrue(line, "worker завершился без ответа")
        return json.loads(line)

    def test_two_requests_same_worker_and_shutdown(self):
        self.start()
        ready = self.receive()
        self.assertEqual(ready["type"], "ready")
        self.assertEqual(ready["backend"], "npu")
        child = (self.root / "pid").read_text()
        for index in range(2):
            base = self.root / str(index)
            request = str(uuid.uuid4())
            self.send(dict(type="transcribe", requestId=request, audioPath=str(self.wav), outputBase=str(base),
                           language="ru", prompt="подсказка", threads=4))
            result = self.receive()
            self.assertEqual(result["requestId"], request)
            self.assertEqual(result["status"], "ok")
            self.assertEqual(Path(result["textPath"]).read_text(), "Тест NPU\n")
            self.assertEqual((self.root / "pid").read_text(), child)
        self.send(dict(type="shutdown"))
        self.assertEqual(self.worker.wait(timeout=5), 0)

    def test_missing_env_is_actionable(self):
        self.start(self.root / "missing-env")
        result = self.receive()
        self.assertEqual(result["type"], "error")
        self.assertIn("Окружение NPU не подготовлено", result["message"])
        self.assertIn("whisper-npu-env", result["message"])

    def test_cancel_kills_npu_child(self):
        self.start(hold=True)
        self.assertEqual(self.receive()["backend"], "npu")
        child = int((self.root / "pid").read_text())
        self.send(dict(type="transcribe", requestId=str(uuid.uuid4()), audioPath=str(self.wav),
                       outputBase=str(self.root / "out"), language="ru", prompt="", threads=4))
        self.worker.kill(); self.worker.wait(timeout=5)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            try:
                state = Path(f"/proc/{child}/stat").read_text().split(") ", 1)[1].split()[0]
            except FileNotFoundError:
                break
            if state == "Z":
                break
            time.sleep(0.05)
        else:
            os.kill(child, signal.SIGKILL)
            self.fail("NPU-процесс остался после отмены")


if __name__ == "__main__":
    unittest.main()
