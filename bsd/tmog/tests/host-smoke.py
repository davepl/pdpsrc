#!/usr/bin/env python3
"""Exercise the production binary against a real PTY on NetBSD, Linux or macOS."""
import errno
import fcntl
import os
import pty
import re
import select
import signal
import struct
import subprocess
import sys
import termios
import time


binary = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./tmog")
escape = re.compile(rb"\x1b(?:\[[0-?]*[ -/]*[@-~]|\([A-Za-z]|[=>MPD])")


def screen(data):
    return escape.sub(b"\n", data.replace(b"\0", b""))


def smoke(term, quit_key):
    master, slave = pty.openpty()
    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 32, 136, 0, 0))
    before = termios.tcgetattr(slave)
    p = subprocess.Popen([binary, "-s", "1", "-n", "8"],
                         stdin=slave, stdout=slave, stderr=slave,
                         env=dict(os.environ, TERM=term))
    output = bytearray()

    def wait_for(pattern, start=0):
        deadline = time.monotonic() + 20
        while not re.search(pattern, screen(output[start:])):
            remaining = deadline - time.monotonic()
            if remaining <= 0 or p.poll() is not None:
                raise AssertionError((term, pattern, repr(screen(output)[-240:])))
            if select.select([master], [], [], remaining)[0]:
                try:
                    output.extend(os.read(master, 8192))
                except OSError as e:
                    if e.errno != errno.EIO:
                        raise

    try:
        wait_for(rb"COMMAND")
        # xterm has AF and 8 colours: white text, bold yellow labels, a bold
        # red heading and green highlights.
        # vt100 has no colour and keeps standout for the heading instead.
        colours = set(re.findall(rb"\x1b\[3[1237]m", output))
        if term == "xterm":
            assert colours >= {b"\x1b[31m", b"\x1b[33m", b"\x1b[37m"}, colours
            assert b"\x1b[1m" in output
        else:
            assert not colours, colours
        assert b"RSS" in screen(output) and b"VSZ" in screen(output)
        wait_for(rb"Mem\s*:\s*\d+K total,\s*\d+K free,\s*\d+K used")
        mem = re.search(rb"Mem\s*:\s*(\d+)K total,\s*(\d+)K free,\s*(\d+)K used",
                        screen(output))
        assert int(mem[1]) > 0 and int(mem[1]) == int(mem[2]) + int(mem[3]), mem
        wait_for(rb"Swap\s*:\s*\d+K total")
        time.sleep(1.3)
        start = len(output)
        os.write(master, b"\x0c")
        wait_for(rb"Cpu\s*:\s*\d+\.\d+% us.*\d+\.\d+% id", start)
        os.write(master, b"h")
        wait_for(rb"Keys: q quit")
        os.write(master, b"hvcM\x0c")
        wait_for(rb"COMMAND", len(output))
        if quit_key:
            os.write(master, b"q")
        else:
            p.send_signal(signal.SIGINT)
        # Keep reading: a full PTY (small on macOS) would block the last frame.
        deadline = time.monotonic() + 10
        while p.poll() is None and time.monotonic() < deadline:
            if select.select([master], [], [], 0.1)[0]:
                try:
                    output.extend(os.read(master, 8192))
                except OSError as e:
                    if e.errno != errno.EIO:
                        raise
        assert p.wait(timeout=1) == 0
        after = termios.tcgetattr(slave)
        # NetBSD schedules typeahead reprocessing the next time a caller
        # reads from this tty after switching back to canonical input.
        pendin = getattr(termios, "PENDIN",
                         0x20000000 if sys.platform.startswith("netbsd") else 0)
        before[3] &= ~pendin
        after[3] &= ~pendin
        assert before == after, (before, after)
        print(f"{term}: live CPU, RAM, swap, controls and terminal restoration passed")
    finally:
        if p.poll() is None:
            p.kill()
            p.wait()
        os.close(master)
        os.close(slave)


smoke("xterm", True)
smoke("vt100", False)
