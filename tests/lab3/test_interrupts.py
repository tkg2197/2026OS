"""Run the timer catch-up and deferred serial echo regressions on QEMU virt."""
import argparse
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]

# Test-only hook in a disposable source tree. Mask real timer interrupts until
# four deadlines have passed, then let the ordinary trap vector handle delivery.
PROBE = """
void test_timer_catchup(void)
{
    int hart = mycpuid();
    push_off();
    uint64 first = next_deadline[hart];
    uint64 start = timer_get_ticks();
    uint64 resume = first + 3 * INTERVAL + INTERVAL / 4;
    while ((int64)(r_time() - resume) < 0)
        ;
    pop_off();

    uint64 timeout = r_time() + 2 * INTERVAL;
    while (timer_get_ticks() == start && (int64)(r_time() - timeout) < 0)
        ;
    push_off();
    uint64 elapsed = timer_get_ticks() - start;
    assert(elapsed >= 4, "lost timer periods");
    assert(next_deadline[hart] == first + elapsed * INTERVAL, "timer phase drift");
    pop_off();
    printf("TIMER CATCHUP OK\\n");
}
"""


def read_until(guest, marker, boot_marker=b"", boot_count=0):
    data = bytearray()
    end = time.monotonic() + 10
    while time.monotonic() < end:
        if not select.select([guest.stdout], [], [], 0.1)[0]:
            continue
        chunk = os.read(guest.stdout.fileno(), 8192)
        if not chunk:
            break
        data.extend(chunk)
        # Lab 3 prints the clock periodically alongside the console echo.
        clean = re.sub(rb"ticks = [0-9]+\n", b"", data)
        if b"panic" in clean:
            raise AssertionError(clean[-500:])
        if marker in clean and clean.count(boot_marker) >= boot_count:
            return clean
    raise AssertionError(f"Timed out waiting for {marker!r}: {data[-300:]!r}")


def check_echo(guest):
    # More than four complete turns of the software ring, including binary
    # input, both erase keys and separate CR/LF conversions.
    body = b"".join(f"{i:03x}".encode() + b"%\x00\xff\b\x7f\r\n" for i in range(240))
    guest.stdin.write(b"<start>" + body + b"<end>")
    guest.stdin.flush()
    data = read_until(guest, b"<end>")
    expected = body.replace(b"\b", b"\b \b").replace(b"\x7f", b"\b \b")
    expected = re.sub(rb"[\r\n]", b"\r\n", expected)
    actual = data.split(b"<start>", 1)[1].split(b"<end>", 1)[0]
    assert actual == expected, f"echo mismatch: got {len(actual)}, expected {len(expected)}"
    # Wake the consumer again after it has had time to sleep.
    time.sleep(0.2)
    guest.stdin.write(b"<wake>")
    guest.stdin.flush()
    read_until(guest, b"<wake>")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--harts", type=int, choices=(1, 2), default=2)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="lab3-irq-") as tmp:
        root = Path(tmp)
        shutil.copytree(ROOT / "src", root / "src")
        for name in ("Makefile", "common.mk", "kernel.ld", "user.ld"):
            if (ROOT / name).exists():
                shutil.copy(ROOT / name, root)
        timer = root / "src/kernel/trap/timer.c"
        timer.write_text(timer.read_text() + PROBE)
        main_c = root / "src/kernel/main.c"
        source = main_c.read_text()
        hook = "    timer_init();"
        assert source.count(hook) == 1
        main_c.write_text(source.replace(hook, hook + """
    extern void test_timer_catchup(void);
    if (hartid == 0)
        test_timer_catchup();"""))
        subprocess.run(["make", "-s", "-j4", "build", f"CPUNUM={args.harts}"], cwd=root, check=True)
        kernel, = (root / "target").rglob("kernel-qemu.elf")
        cmd = ["qemu-system-riscv64", "-machine", "virt", "-bios", "default", "-kernel", str(kernel),
               "-m", "130M", "-smp", str(args.harts), "-display", "none", "-monitor", "none", "-serial", "stdio"]
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as guest:
            try:
                read_until(guest, b"TIMER CATCHUP OK\n", b"proczero: hello world!", 1)
                check_echo(guest)
            finally:
                guest.terminate()
        print(f"PASS {args.harts} hart(s): timer catch-up and phase, binary UART paste and wakeup")


if __name__ == "__main__":
    main()
