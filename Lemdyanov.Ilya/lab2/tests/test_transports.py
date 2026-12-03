import subprocess
import unittest
from pathlib import Path


BIN = Path(__file__).resolve().parents[1] / "bin"


class TransportTest(unittest.TestCase):
    def test_bidirectional_large_messages(self):
        outbound = "h" * 65536
        inbound = "c" * 65536
        commands = f"host all {outbound}\nclient host {inbound}\n/quit\n".encode()

        for transport in ("sock", "mq"):
            with self.subTest(transport=transport):
                with subprocess.Popen(
                    [BIN / f"host_{transport}"],
                    stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                ) as process:
                    output, errors = process.communicate(commands, timeout=15)
                    self.assertEqual(process.returncode, 0, errors.decode())

                messages = [line for line in output.decode().splitlines() if "): " in line]
                self.assertEqual(messages, [
                    f"[хост] хост (общее): {outbound}",
                    f"[клиент] хост (общее): {outbound}",
                    f"[клиент] клиент (личное): {inbound}",
                    f"[хост] клиент (личное): {inbound}",
                ])
                if transport == "mq":
                    self.assertFalse(list(Path("/dev/mqueue").glob(f"ipc-chat-mq-{process.pid}-*")))
