"""Run the four Lab 9 ELF programs with a fresh disk for each boot."""
import re

from qemu import run


def boot(case, inputs=()):
    log = run(9, case, "======== test sucess ========", inputs=inputs)
    assert f"run ./test_{case} test_{case}" in log, log
    assert "test fail" not in log and "user fault" not in log, log
    return log.replace("\0", "")


def main():
    log = boot(1, [("INPUT: ", "lab9-console\n")])
    assert "arg 0 = test_1\narg 1 = 111\narg 2 = 222\narg 3 = 333\n" in log, log
    assert "OUTPUT: lab9-console\nERROR: lab9-console\n" in log, log
    print("PASS exec arguments and stdio")

    log = boot(2)
    assert "size = 12390, offset = 12390" in log, log
    assert "read data = 498:ABCDEFGHIJKLMNOPQRST 499:ABCDEFGHIJKLMNOPQRST " in log, log
    assert "name = ABC.txt\n" in log, log
    print("PASS file size, seek, read and directory listing")

    log = boot(3)
    assert "current work directory = /new_workdir/2025_12_22/19:00\n" in log, log
    assert "read data = hello world!\n" in log and "nlink = 2, size = 12" in log, log
    _, linked, unlinked = log.split("directory root:")
    for name in ("new_workdir", "link.txt"):
        assert f"name = {name}\n" in linked and f"name = {name}\n" not in unlinked, log
    assert "name = dev\n" in unlinked, log
    print("PASS relative paths, hard links and removal")

    log = boot(4, [("Q1: ", "Hello\n"), ("Q2: ", "Guess who I am\n"),
                   ("Q3: ", "How many free memory left\n"), ("Q4: ", "Good job\n")])
    for name in ("stdin", "stdout", "stderr", "zero", "null", "gpt0"):
        assert f"name = {name}\n" in log, log
    assert "\n" + "0 " * 32 + "\n" in log, log
    assert "A1: Hi, I am gpt0!" in log, log
    assert re.search(r"A2: Your procid is \d+ and name is test_4\.", log), log
    assert re.search(r"A3: We have \d+ free pages in kernel space, \d+ free pages in user space!", log), log
    assert "A4: Thanks for your kind words!" in log, log
    print("PASS device nodes, zero, null and gpt0")


if __name__ == "__main__":
    main()
