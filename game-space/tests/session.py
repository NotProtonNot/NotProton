"""Exercise the real watcher with separate processes, no Wine or running Steam required."""

import contextlib
import os
import pathlib
import select
import signal
import socket
import subprocess
import sys
import tempfile
import time


def peer():
    with socket.socket(socket.AF_UNIX) as channel:
        channel.connect(os.path.join(os.environ["NOTPROTON_GAME_SESSION"], "dock"))
        # The parent can drive multiple, independently killable Wine stand-ins.
        for line in sys.stdin.buffer:
            if line == b"?\n":
                reply = channel.recv(1) if select.select([channel], [], [], 0.1)[0] else b"."
            else:
                channel.sendall(line[:-1])
                reply = b"!"
            os.write(1, reply or b"X")


def stop(p):
    if p.poll() is None:
        p.terminate()
        try:
            p.wait(timeout=2)
        except subprocess.TimeoutExpired:
            p.kill()
            p.wait(timeout=2)


class App:
    def __init__(self, stack, env):
        self.p = stack.enter_context(subprocess.Popen(
            [sys.executable, __file__, "--peer"], env=env,
            stdin=subprocess.PIPE, stdout=subprocess.PIPE))
        stack.callback(stop, self.p)

    def transfer(self, message):
        self.p.stdin.write(message + b"\n")
        self.p.stdin.flush()
        assert select.select([self.p.stdout], [], [], 3)[0], "no response from mock Wine app"
        return self.p.stdout.read(1)

    def send(self, message):
        assert self.transfer(message) == b"!"

    def expect(self, message):
        end = time.monotonic() + 2
        while True:
            result = self.transfer(b"?")
            if result != b"." or time.monotonic() >= end or message == b".":
                assert result == message, (result, message)
                return

    def close(self):
        self.p.stdin.close()
        assert self.p.wait(timeout=2) == 0


@contextlib.contextmanager
def session(watch):
    with contextlib.ExitStack() as stack:
        root = stack.enter_context(tempfile.TemporaryDirectory(dir="/tmp"))
        env = dict(os.environ, NOTPROTON_GAME_SESSION=root)
        marker = pathlib.Path(root) / "ready"
        shim = 'printf "%s" "$1" > "$NOTPROTON_GAME_SESSION/ready"; exec /bin/sleep 15'
        child = stack.enter_context(subprocess.Popen(
            [watch, "/bin/sh", "-c", shim, "shim", "argument with spaces"], env=env))
        stack.callback(stop, child)
        for _ in range(300):
            if marker.exists() and marker.read_text() == "argument with spaces":
                break
            time.sleep(0.01)
        else:
            raise AssertionError("watcher did not start its command with the expected environment and argv")
        yield child, lambda: App(stack, env)
        if child.poll() is not None:
            assert not (pathlib.Path(root) / "dock").exists()


def test(watch):
    with session(watch) as (first, app), session(watch) as (second, other_app):
        launcher, game, helper = app(), app(), app()
        other_game = other_app()
        launcher.send(b"\x01")
        launcher.expect(b"+")
        other_game.send(b"\x02")
        other_game.expect(b"+")
        game.send(b"\x02")
        launcher.expect(b"-")
        game.expect(b".")  # no second icon until the old owner confirms demotion
        launcher.send(b"-")
        game.expect(b"+")
        helper.send(b"\x01")
        helper.expect(b".")
        helper.p.kill()
        helper.p.wait(timeout=2)
        game.send(b"\x00")
        game.expect(b"-")
        game.send(b"-")
        launcher.expect(b"+")
        launcher.close()
        game.send(b"\x02")
        game.expect(b"+")
        game.p.kill()
        game.p.wait(timeout=2)
        assert first.poll() is None  # Only the shim determines when the game is done.
        assert second.poll() is None
        first.terminate()
        assert first.wait(timeout=3) == 128 + signal.SIGTERM
        other_game.expect(b".")
        other_game.close()
        second.terminate()
        assert second.wait(timeout=3) == 128 + signal.SIGTERM

    with tempfile.TemporaryDirectory(dir="/tmp") as root:
        env = dict(os.environ, NOTPROTON_GAME_SESSION=root)
        assert subprocess.call([watch, "/bin/sh", "-c", "exit 47"], env=env, timeout=3) == 47
        assert subprocess.call([watch, "invalid-path"], env=env, timeout=3) == 64
        assert subprocess.call([watch, root + "/missing"], env=env, timeout=3) == 127
        assert not (pathlib.Path(root) / "dock").exists()
        os.chmod(root, 0o755)
        assert subprocess.call([watch, "/bin/sh", "-c", 'test -z "$NOTPROTON_GAME_SESSION"'],
                               env=env, timeout=3) == 0
    print("game-watch: handoff, helper exits, session lifetime, isolation and fallback passed")


if __name__ == "__main__":
    if sys.argv[1] == "--peer":
        peer()
    else:
        test(sys.argv[1])
