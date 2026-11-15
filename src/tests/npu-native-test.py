"""Диагностика нативного helper; Python используется только тестовым драйвером."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

helper, runtime = sys.argv[1:]
env = dict(os.environ)
env['LD_LIBRARY_PATH'] = str(Path(runtime)/'runtime/lib/intel64') + ':' + str(Path(runtime)/'runtime/3rdparty/tbb/lib')
with tempfile.TemporaryDirectory() as folder:
    for model in (str(Path(folder)/'missing'),folder):
        result=subprocess.run([helper,'--check','--model',model],env=env,capture_output=True,text=True,timeout=30)
        assert result.returncode != 0
        reply=json.loads(result.stdout)
        assert reply['ok'] is False
        assert 'модел' in reply['message'].lower()
        assert 'Python' not in result.stderr
