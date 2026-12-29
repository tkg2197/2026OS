"""Build a lab case in isolation and stop QEMU when its serial output is complete."""
import os
import re
import select
import shlex
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def run(lab, case, until, *, inputs=(), timeout=30, harts=2, check_disk=None):
    with tempfile.TemporaryDirectory(prefix=f"lab{lab}-") as temp:
        source = Path(temp)
        shutil.copytree(ROOT / "src", source / "src")
        for path in (ROOT / "Makefile", ROOT / "common.mk", *ROOT.glob("*.ld")):
            shutil.copy(path, source)
        program = source / ("src/kernel/fs/fs.c" if lab == 8 else "src/user/initcode.c")
        macro = f"#define LAB{lab}_TEST"
        code, count = re.subn(rf"^{macro} \d+$", f"{macro} {case}", program.read_text(), flags=re.M)
        if count != 1:
            raise ValueError(f"Expected one {macro} in {program.name} on branch lab{lab}")
        program.write_text(code)

        make = ["make", "-s", f"CPUNUM={harts}"]
        subprocess.run([*make, "-j4", "build"], cwd=source, check=True)
        # Use the same kernel, image and device options as make run.
        plan = subprocess.check_output([*make, "-n", "run"], cwd=source, text=True)
        command = shlex.split(plan.splitlines()[-1])
        with subprocess.Popen(command, cwd=source, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as vm:
            try:
                log = read_serial(vm, until, inputs, timeout)
            finally:
                vm.terminate()
        if check_disk:
            target = "qemu-1" if harts == 1 else "qemu"
            check_disk(source / "target" / target / "mkfs/disk.img")
        return log


def read_serial(vm, until, inputs, timeout):
    deadline = time.monotonic() + timeout
    log = ""
    for marker, reply in [*inputs, (until, None)]:
        start = len(log)
        pattern = re.compile(re.escape(marker)) if isinstance(marker, str) else marker
        while not pattern.search(log, start):
            left = max(0, deadline - time.monotonic())
            if not select.select([vm.stdout], [], [], left)[0]:
                raise TimeoutError(f"Waiting for {marker!r}\n{log}")
            chunk = os.read(vm.stdout.fileno(), 4096)
            if not chunk:
                raise RuntimeError(f"QEMU exited early\n{log}")
            log += chunk.decode(errors="replace").replace("\r", "")
            if re.search(r"panic:.*\n", log):
                raise AssertionError(log)
        if reply is not None:
            vm.stdin.write(reply.encode())
            vm.stdin.flush()
    return log
