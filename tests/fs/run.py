"""Run all LAB7_TEST cases with a fresh disk per boot."""
import re

from qemu import run


def check_disk(path):
    with path.open("rb") as disk:
        disk.seek(5000 * 4096)
        assert disk.read(10) == b"ABCDEFGH\n\0"


def check_cache(log):
    assert "write data: ABCDEFGH\nread data: ABCDEFGH\n" in log, log
    lists = re.findall(r"(?:1\.active|2\.inactive) list:\n(.*?)over!", log, re.S)
    assert len(lists) == 12, log
    expected = [
        ([], [0] + [-1] * 7),
        ([], [5000, 0] + [-1] * 6),
        ([], [5000] + [-1] * 7),
        ([5000, 5003, 5007, 5002, 5004], [-1] * 3),
        ([5003, 5002], [5004, 5000, 5007] + [-1] * 3),
        ([5003, 5002], [-1] * 6),
    ]
    for state, (active, inactive) in enumerate(expected):
        for rows, blocks, ref in [(lists[state * 2], active, 1), (lists[state * 2 + 1], inactive, 0)]:
            actual = re.findall(r"ref = (\d+).*?block\[(-?\d+)\]", rows)
            assert actual == [(str(ref), str(block)) for block in blocks], (state + 1, rows)


def main():
    log = run(7, 1, "hello, world!\n")
    assert "data region:  block[1067 - 1311786]" in log, log
    print("PASS Lab7 superblock", flush=True)

    log = run(7, 2, "inode bitmap alloced bits:\nover!\n")
    bits = re.findall(r"bitmap alloced bits:\n([\d ]*)over!", log)
    assert [list(map(int, row.split())) for row in bits] == [
        list(range(1067, 1087)), list(range(1068, 1087, 2)), [], list(range(20)), []
    ], log
    print("PASS Lab7 block and inode bitmaps", flush=True)

    end = re.compile(r"state-6 .*?2.inactive list:.*?over!\n", re.S)
    check_cache(run(7, 3, end, check_disk=check_disk))
    print("PASS Lab7 LRU order, references and on-disk contents", flush=True)


if __name__ == "__main__":
    main()
