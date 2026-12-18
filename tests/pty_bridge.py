"""Two private PTYs form a full-duplex null modem. No physical ports."""
import os
import pty
import select
import subprocess
import sys
import tty

a, left = pty.openpty()
b, right = pty.openpty()
for fd in left, right:
    tty.setraw(fd)
with subprocess.Popen([sys.argv[1], os.ttyname(left), os.ttyname(right)]) as child:
    try:
        while child.poll() is None:
            for src in select.select([a, b], [], [], 0.05)[0]:
                chunk = os.read(src, 71)
                while chunk:
                    n = os.write(b if src == a else a, chunk)
                    chunk = chunk[n:]
    finally:
        if child.poll() is None:
            child.kill()
sys.exit(child.returncode)
