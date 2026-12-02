"""Controlled layer-client updates for moving-background validation workloads."""
import os
import select
import subprocess
import threading
import time


class Background:
    def __init__(self, binary, output, mode, hz, env, log):
        self.mode, self.hz = mode, hz
        self.process = subprocess.Popen([str(binary), output, '0'], env={**env, 'LAYER_CONTROL': '1'},
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=log, bufsize=0)
        self.log = log
        self.buffer = b''
        self.ready = threading.Event()
        self.stopping = threading.Event()
        self.error = None
        self.updates = 0
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def _line(self):
        deadline = time.monotonic() + 10
        while b'\n' not in self.buffer:
            if self.stopping.is_set():
                raise InterruptedError()
            if time.monotonic() >= deadline:
                raise RuntimeError('Background fixture stopped acknowledging updates')
            if select.select([self.process.stdout], [], [], .1)[0]:
                chunk = os.read(self.process.stdout.fileno(), 65536)
                if not chunk:
                    raise RuntimeError('Background fixture exited')
                self.buffer += chunk
        line, self.buffer = self.buffer.split(b'\n', 1)
        text = line.decode()
        self.log.write(text + '\n')
        self.log.flush()
        return text

    def _command(self, action, label, value):
        self.process.stdin.write(f'{action} {label} {value}\n'.encode())
        while self._line() != f'done {label} callbacks 1':
            pass

    def _run(self):
        try:
            while self._line() != 'ready':
                pass
            if self.mode == 'small-updates':
                self._command('color', 'base', 'FF204020')
            self.ready.set()
            while not self.stopping.is_set():
                started = time.monotonic()
                action = 'color' if self.mode == 'changing' else 'child-color'
                color = 'FF204080' if self.updates % 2 else 'FF804020'
                self._command(action, f'update-{self.updates}', color)
                self.updates += 1
                self.stopping.wait(max(0, 1 / self.hz - (time.monotonic() - started)))
        except InterruptedError:
            pass
        except Exception as error:
            if not self.stopping.is_set():
                self.error = str(error)
        finally:
            self.ready.set()

    def check(self):
        if self.error:
            raise RuntimeError(self.error)
        return self.ready.is_set()
