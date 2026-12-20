# SPDX-License-Identifier: GPL-3.0-or-later
"""Runner.run(idle=...): a silent process and what it started are killed and reported STALLED. Run: python game-build/release/tests/lift_stall_test.py"""
import os, sys, time, tempfile
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import fefw_build as f
with tempfile.TemporaryDirectory() as d:
    r = f.Runner(os.path.join(d, 'cancel'))
    t = time.time()
    rc, tail = r.run([sys.executable, '-c', 'import subprocess,sys,time; print("hi", flush=True); subprocess.Popen([sys.executable,"-c","import time; time.sleep(60)"]); time.sleep(60)'], idle=3)
    print(rc, repr(tail), round(time.time() - t, 1))
    assert rc == f.STALLED and time.time() - t < 20
    rc, tail = r.run([sys.executable, '-c', 'import time\nfor i in range(4): print(i, flush=True); time.sleep(2)'], idle=5)
    print(rc, repr(tail)); assert rc == 0
print('ok')
