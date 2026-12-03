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


BIN = Path(__file__).resolve().parents[1] / "bin"
TRANSPORTS = ("fifo", "sock", "mq")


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


def descriptors(pid):
    for fd in Path(f"/proc/{pid}/fd").iterdir():
        try:
            yield fd.readlink()
        except FileNotFoundError:
            continue


class TransportTest(unittest.TestCase):
    def spawn_host(self, transport, *args, gui=False):
        parameters = [] if gui else ["--console"]
        environment = dict(os.environ, QT_QPA_PLATFORM="offscreen") if gui else None
        process = subprocess.Popen(
            [BIN / f"host_{transport}", *parameters, *args],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            start_new_session=True, env=environment,
        )
        self.addCleanup(self.close_host, process)
        return process

    @staticmethod
    def close_host(process):
        if process.stdout.closed:
            return
        try:
            process.communicate(timeout=6)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.communicate(timeout=6)

    def start_chat(self, transport, *args, gui=False):
        process = self.spawn_host(transport, *args, gui=gui)
        output = bytearray()
        read_until(process.stdout.fileno(), output, "Выход: /quit")
        child = int(re.search(rb"PID (\d+)", output).group(1))

        if transport == "fifo":
            resources = [
                fd.parent for fd in descriptors(process.pid) if fd.name == "client_to_host"
            ]
            self.assertEqual(len(resources), 1)
            self.assertTrue((resources[0] / "client_to_host").is_fifo())
            self.assertTrue((resources[0] / "host_to_client").is_fifo())
        elif transport == "mq":
            resources = [
                Path("/dev/mqueue", fd.name) for fd in descriptors(process.pid)
                if fd.name.startswith(f"ipc-chat-mq-{process.pid}-")
            ]
            self.assertEqual(len(resources), 2)
            if os.path.ismount("/dev/mqueue"):
                self.assertTrue(all(path.exists() for path in resources))
        else:
            resources = []
        return process, output, child, resources

    def assert_clean(self, child, resources):
        self.assertFalse(Path(f"/proc/{child}").exists(), f"Остался процесс {child}")
        for path in resources:
            self.assertFalse(path.exists(), f"Остался ресурс {path}")

    def test_bidirectional_large_messages_and_eof(self):
        outbound = "h" * 65536
        inbound = "c" * 65536
        commands = f"host all {outbound}\nclient host {inbound}".encode()

        for transport in TRANSPORTS:
            with self.subTest(transport=transport):
                process, _, child, resources = self.start_chat(transport)
                output, errors = process.communicate(commands, timeout=15)
                self.assertEqual(process.returncode, 0, errors.decode())
                messages = [line for line in output.decode().splitlines() if "): " in line]
                self.assertEqual(messages, [
                    f"[хост] хост (общее): {outbound}",
                    f"[клиент] хост (общее): {outbound}",
                    f"[клиент] клиент (личное): {inbound}",
                    f"[хост] клиент (личное): {inbound}",
                ])
                self.assert_clean(child, resources)

    def test_separate_terminal_privacy_and_quit(self):
        for transport in TRANSPORTS:
            with self.subTest(transport=transport):
                terminal, slave = pty.openpty()
                self.addCleanup(os.close, terminal)
                self.addCleanup(os.close, slave)
                settings = termios.tcgetattr(slave)
                settings[3] &= ~termios.ECHO
                termios.tcsetattr(slave, termios.TCSANOW, settings)

                process, host_log, child, resources = self.start_chat(
                    transport, "--client-tty", os.ttyname(slave)
                )
                host_fd = process.stdout.fileno()
                client_log = bytearray()
                read_until(terminal, client_log, "Ввод клиента")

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
                process.wait(timeout=6)
                host_tail, errors = process.communicate(timeout=5)
                self.assertNotIn("только-клиенту".encode(), host_tail)
                self.assertEqual(process.returncode, 0, errors.decode())
                self.assert_clean(child, resources)

    def test_idle_ends_clients_and_cleans_resources(self):
        sessions = []
        for transport in TRANSPORTS:
            process, output, child, resources = self.start_chat(transport)
            send_line(process, "client all активность")
            read_until(process.stdout.fileno(), output, "[хост] клиент (общее): активность")
            sessions.append((transport, process, output, child, resources, time.monotonic()))

        time.sleep(8)
        for transport, process, output, child, resources, started in sessions:
            with self.subTest(transport=transport):
                send_line(process, "host all ожидание")
                read_until(process.stdout.fileno(), output, "[клиент] хост (общее): ожидание")

        for transport, process, _, child, resources, started in sessions:
            with self.subTest(transport=transport):
                process.wait(timeout=max(1, started + 68 - time.monotonic()))
                elapsed = time.monotonic() - started
                _, errors = process.communicate(timeout=5)
                self.assertEqual(process.returncode, 1, errors.decode())
                self.assertIn("сигналом 9", errors.decode())
                self.assertGreaterEqual(elapsed, 59)
                self.assertLess(elapsed, 67)
                self.assert_clean(child, resources)

    def test_unresponsive_client_during_exchange_or_shutdown(self):
        sessions = []
        for transport in TRANSPORTS:
            for command, diagnostic in (
                ("host all ждём подтверждения", "sem_timedwait"),
                ("/quit", "Тайм-аут завершения клиента"),
            ):
                process, _, child, resources = self.start_chat(transport)
                os.kill(child, signal.SIGSTOP)
                send_line(process, command)
                sessions.append((transport, process, child, resources, diagnostic))

        for transport, process, child, resources, diagnostic in sessions:
            with self.subTest(transport=transport, diagnostic=diagnostic):
                process.wait(timeout=8)
                _, errors = process.communicate(timeout=5)
                self.assertEqual(process.returncode, 1, errors.decode())
                self.assertIn(diagnostic, errors.decode())
                self.assertIn("сигналом 9", errors.decode())
                self.assert_clean(child, resources)

    def test_queue_send_timeout_when_full(self):
        process, _, child, resources = self.start_chat("mq")
        os.kill(child, signal.SIGSTOP)
        command = f"host all {'x' * 65536}\n".encode()
        _, errors = process.communicate(command, timeout=8)
        self.assertEqual(process.returncode, 1, errors.decode())
        self.assertIn(b"mq_timedsend", errors)
        self.assertIn("сигналом 9", errors.decode())
        self.assert_clean(child, resources)

    def test_interrupt_and_termination_clean_resources(self):
        for transport in TRANSPORTS:
            for signum in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
                with self.subTest(transport=transport, signum=signum):
                    process, _, child, resources = self.start_chat(transport)
                    if signum == signal.SIGINT:
                        os.killpg(process.pid, signum)
                    else:
                        process.send_signal(signum)
                    process.wait(timeout=6)
                    _, errors = process.communicate(timeout=5)
                    self.assertEqual(process.returncode, 0, errors.decode())
                    self.assert_clean(child, resources)

    def test_unexpected_client_exit_during_idle(self):
        for transport in TRANSPORTS:
            with self.subTest(transport=transport):
                process, _, child, resources = self.start_chat(transport)
                os.kill(child, signal.SIGKILL)
                process.wait(timeout=3)
                _, errors = process.communicate(timeout=5)
                self.assertEqual(process.returncode, 1, errors.decode())
                self.assertIn("сигналом 9", errors.decode())
                self.assert_clean(child, resources)

    def test_invalid_and_overlong_input_preserves_session(self):
        commands = (
            "bad\n" + "host all " + "x" * 100000 + "\nclient all после-ошибки\n/quit\n"
        ).encode()
        for transport in TRANSPORTS:
            with self.subTest(transport=transport):
                process, _, child, resources = self.start_chat(transport)
                output, errors = process.communicate(commands, timeout=8)
                self.assertEqual(process.returncode, 0, errors.decode())
                self.assertEqual(errors.decode().count("Ожидается"), 2)
                self.assertIn("[хост] клиент (общее): после-ошибки", output.decode())
                self.assert_clean(child, resources)

    def test_graphical_host_receives_terminal_client_messages(self):
        for transport in TRANSPORTS:
            with self.subTest(transport=transport):
                process, output, child, resources = self.start_chat(transport, gui=True)
                send_line(process, "host сообщение-в-окно")
                read_until(process.stdout.fileno(), output, "[клиент] клиент (личное): сообщение-в-окно")
                send_line(process, "/quit")
                read_until(process.stdout.fileno(), output, "Клиент завершился, код 0")
                self.assertNotIn("[хост] клиент".encode(), output)
                process.send_signal(signal.SIGTERM)
                process.wait(timeout=6)
                _, errors = process.communicate(timeout=5)
                self.assertEqual(process.returncode, 0, errors.decode())
                self.assert_clean(child, resources)
