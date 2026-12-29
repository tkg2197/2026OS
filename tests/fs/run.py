"""Run all LAB8_TEST cases, including the full double-indirect write."""
import re

from qemu import run


def main():
    end = "============= test end =============\n"
    log = run(8, 1, end)
    bits = re.findall(r"inode bitmap alloced bits:\n([\d ]*)over!", log)
    assert [list(map(int, row.split())) for row in bits] == [
        [0, 1, 2], [0, 1, 2, 3, 4], [0, 1, 2, 4], [0, 1, 2]
    ], log
    print("PASS Lab8 inode lifetime", flush=True)

    log = run(8, 2, end, timeout=360)
    assert "read data: 1 2 3 4 5 6 7 8 9 0\n" in log, log
    assert "size = 174940000\n" in log and "read data: GHABCDEF\n" in log, log
    print("PASS Lab8 small and double-indirect file reads", flush=True)

    log = run(8, 3, end)
    assert "read data: ABCDEFGHI\nread data: abcdefghi\n" in log, log
    initial, created, removed = log.split("inode_num = 0, dentries:\n")[1:]
    assert "name = new_dir" not in initial and "name = new_dir" not in removed, log
    assert "offset = 256, inode_num = 3, name = new_dir" in created, log
    print("PASS Lab8 directory lookup, insertion and deletion", flush=True)

    log = run(8, 4, end)
    assert "get a name = file.txt\n" in log and "inode aaabb:\n" in log, log
    assert "read data: This is file context!\n" in log, log
    print("PASS Lab8 absolute path and parent lookup", flush=True)


if __name__ == "__main__":
    main()
