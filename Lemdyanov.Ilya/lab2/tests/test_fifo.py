import os
import pty
import re
import select
import signal
import subprocess
import termios
import time
import unittest
from pathlib import Path


HOST = Path(__file__).resolve().parents[1] / "bin" / "host_fifo"


def read_until(fd, output, text, timeout=5):
    marker = text.encode()
    deadline = time.monotonic() + timeout
    while marker not in output:
        remaining = max(0, deadline - time.monotonic())
        if not select.select([fd], [], [], remaining)[0]:
            raise AssertionError(f"Не дождались {text!r}: {output.decode(errors='replace')}")
        data = os.read(fd, 8192)
        if not data:
            raise AssertionError(f"Поток закрылся до {text!r}: {output.decode(errors='replace')}")
        output.extend(data)


def send_line(process, text):
    process.stdin.write((text + "\n").encode())
    process.stdin.flush()


def fifo_directory(pid):
    for fd in Path(f"/proc/{pid}/fd").iterdir():
        try:
            target = fd.readlink()
        except FileNotFoundError:
            continue
        if target.name == "client_to_host" and target.parent.name.startswith("ipc-chat-"):
            return target.parent
    raise AssertionError("Хост не открыл именованный канал")


class FifoChatTest(unittest.TestCase):
    def start_chat(self, *args):
        process = subprocess.Popen(
            [HOST, *args], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            start_new_session=True,
        )
        self.addCleanup(self.close_chat, process)
        return process

    @staticmethod
    def close_chat(process):
        if process.stdout.closed:
            return
        try:
            process.communicate(timeout=6)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate(timeout=6)

    def test_shared_console_message_order_and_eof(self):
        large = "x" * 65536
        result = subprocess.run(
            [HOST],
            input=f"host all первое\nclient host второе\nclient all {large}",
            encoding="utf-8",
            capture_output=True,
            timeout=10,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        messages = [line for line in result.stdout.splitlines() if "): " in line]
        self.assertEqual(messages, [
            "[хост] хост (общее): первое",
            "[клиент] хост (общее): первое",
            "[клиент] клиент (личное): второе",
            "[хост] клиент (личное): второе",
            f"[клиент] клиент (общее): {large}",
            f"[хост] клиент (общее): {large}",
        ])

    def test_separate_terminal_private_messages_and_quit(self):
        terminal, slave = pty.openpty()
        self.addCleanup(os.close, terminal)
        self.addCleanup(os.close, slave)
        settings = termios.tcgetattr(slave)
        settings[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, settings)

        process = self.start_chat("--client-tty", os.ttyname(slave))
        host_fd = process.stdout.fileno()
        host_log = bytearray()
        client_log = bytearray()
        read_until(host_fd, host_log, "Выход: /quit")
        read_until(terminal, client_log, "Ввод клиента")
        directory = fifo_directory(process.pid)

        send_line(process, "host только-хосту")
        read_until(host_fd, host_log, "[хост] хост (личное): только-хосту")
        send_line(process, "all привет-от-хоста")
        read_until(terminal, client_log, "[клиент] хост (общее): привет-от-хоста")

        os.write(terminal, "client только-клиенту\n".encode())
        read_until(terminal, client_log, "[клиент] клиент (личное): только-клиенту")
        os.write(terminal, "host личное-от-клиента\n".encode())
        read_until(host_fd, host_log, "[хост] клиент (личное): личное-от-клиента")
        read_until(terminal, client_log, "[клиент] клиент (личное): личное-от-клиента")

        self.assertNotIn("только-клиенту".encode(), host_log)
        self.assertNotIn("только-хосту".encode(), client_log)
        os.write(terminal, b"/quit\n")
        host_tail, errors = process.communicate(timeout=5)
        self.assertNotIn("только-клиенту".encode(), host_tail)
        self.assertEqual(process.returncode, 0, errors.decode())
        self.assertFalse(directory.exists())

    def test_idle_ends_client_and_cleans_fifo(self):
        process = self.start_chat()
        host_fd = process.stdout.fileno()
        output = bytearray()
        read_until(host_fd, output, "Выход: /quit")
        directory = fifo_directory(process.pid)
        send_line(process, "client all активность")
        read_until(host_fd, output, "[хост] клиент (общее): активность")
        started = time.monotonic()

        time.sleep(8)
        send_line(process, "host all ожидание")
        read_until(host_fd, output, "[клиент] хост (общее): ожидание")
        process.wait(timeout=58)
        elapsed = time.monotonic() - started
        _, errors = process.communicate(timeout=5)
        self.assertEqual(process.returncode, 1, errors.decode())
        self.assertIn("сигналом 9", errors.decode())
        self.assertGreaterEqual(elapsed, 59)
        self.assertLess(elapsed, 67)
        self.assertFalse(directory.exists())

    def test_exchange_timeout_reaps_unresponsive_client(self):
        process = self.start_chat()
        output = bytearray()
        read_until(process.stdout.fileno(), output, "Выход: /quit")
        directory = fifo_directory(process.pid)
        client = int(re.search(rb"PID (\d+)", output).group(1))
        os.kill(client, signal.SIGSTOP)

        started = time.monotonic()
        send_line(process, "host all ожидаем подтверждение")
        process.wait(timeout=8)
        elapsed = time.monotonic() - started
        _, errors = process.communicate(timeout=5)
        self.assertEqual(process.returncode, 1, errors.decode())
        self.assertIn(b"sem_timedwait", errors)
        self.assertIn("сигналом 9", errors.decode())
        self.assertGreaterEqual(elapsed, 4.9)
        self.assertFalse(directory.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
