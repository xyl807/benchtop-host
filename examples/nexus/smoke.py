"""Linux demo regression. No hardware, fixed ports or preconfigured secrets needed."""
import argparse
from contextlib import contextmanager
import os
from pathlib import Path
import pty
import re
import secrets
import select
import subprocess
import tempfile
import threading
import time
import tty


@contextmanager
def cable():
    # Bridge two PTY masters. Each program opens one slave via QSerialPort.
    a, left = pty.openpty()
    b, right = pty.openpty()
    done = threading.Event()

    def bridge():
        while not done.is_set():
            for fd in select.select([a, b], [], [], 0.05)[0]:
                chunk = os.read(fd, 127)
                while chunk:
                    chunk = chunk[os.write(b if fd == a else a, chunk):]

    tty.setraw(left)
    tty.setraw(right)
    thread = threading.Thread(target=bridge, daemon=True)
    thread.start()
    try:
        yield os.ttyname(left), os.ttyname(right)
    finally:
        done.set()
        thread.join(1)
        for fd in a, b, left, right:
            os.close(fd)


@contextmanager
def server(args, directory, *options):
    trace = directory / "server.txt"
    with trace.open("wb") as output:
        process = subprocess.Popen([args.server, "--trace", *options], stdout=output,
                                   stderr=subprocess.STDOUT)
        try:
            for _ in range(200):
                text = trace.read_text(errors="replace")
                match = re.search(r"TCP 127[.]0[.]0[.]1 (\d+) (\d+)", text)
                if (match or "Serial " in text) and process.poll() is None:
                    yield match[1] if match else None
                    return
                if process.poll() is not None:
                    break
                time.sleep(0.025)
            raise RuntimeError("Server did not start: " + text)
        finally:
            process.terminate()
            try:
                process.wait(3)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait()


def run(args, directory, *options):
    result = subprocess.run([args.client, "--log-dir", directory, *options], timeout=50,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if result.returncode or "verified points" not in result.stdout:
        raise RuntimeError(result.stdout)
    print(*options, next(line for line in result.stdout.splitlines() if "verified points" in line))


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("server", type=Path)
    cli.add_argument("client", type=Path)
    cli.add_argument("--tcp-only", action="store_true")
    args = cli.parse_args()
    args.server, args.client = args.server.resolve(), args.client.resolve()
    token = secrets.token_hex(24)
    os.environ["BENCHTOP_DEMO_TOKEN"] = token
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        tcp = ["--port", "0", "--data-port", "0"]
        with server(args, directory, *tcp) as port:
            for mode in ([], ["--stop"], ["--fail"]):
                run(args, directory, "--port", port, *mode)
        with server(args, directory, *tcp, "--reclaim") as port:
            run(args, directory, "--port", port, "--reclaim")
        if not args.tcp_only:
            with cable() as (left, right):
                with server(args, directory, "--serial", left):
                    run(args, directory, "--serial", right)
            with cable() as (left, right):
                with server(args, directory, "--serial", left, "--also-tcp", *tcp) as port:
                    run(args, directory, "--port", port)
                    run(args, directory, "--serial", right, "--fail")
        traffic = (directory / "benchtop.log").read_text()
        beats = (directory / "benchtop-heartbeat.log").read_text()
        trace = (directory / "server.txt").read_text()
        if ("session.heartbeat" in traffic or "session.heartbeat" not in beats or
                "instrument.command" not in traffic or token in traffic + beats + trace or
                any(tag not in trace for tag in ("[REQUEST]", "[RESPONSE]", "[EVENT]"))):
            raise RuntimeError("Check traffic redaction, heartbeat routing and server tracing")


if __name__ == "__main__":
    main()
