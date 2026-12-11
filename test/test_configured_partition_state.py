#!/usr/bin/env python3
"""Check that configured partitions restore independent state on restart."""
import pathlib
import socket
import subprocess
import sys
import tempfile
import time
import unittest

MPD = str(pathlib.Path(sys.argv.pop(1)).resolve())


class PartitionStateTest(unittest.TestCase):
    def test_disabled_output_restored(self):
        self.check_restart(saved_enabled=False)

    def test_configured_disabled_overrides_saved_enabled(self):
        self.check_restart(saved_enabled=True)

    def check_restart(self, saved_enabled):
        with tempfile.TemporaryDirectory(prefix="mpd-partition-") as tmp:
            directory = pathlib.Path(tmp)
            socket_path = directory / "socket"
            config = directory / "mpd.conf"
            log_path = directory / "mpd.log"

            def write_config(enabled):
                config.write_text(
                    f'bind_to_address "{socket_path}"\n'
                    f'state_file "{directory / "state"}"\n'
                    'audio_output {\n type "null"\n name "null"\n'
                    f' enabled "{enabled}"\n}}\n'
                    'partition {\n name "other"\n output "null"\n}\n'
                )

            write_config("yes")

            def diagnostics():
                return log_path.read_text(errors="replace") if log_path.exists() else ""

            def start(log):
                process = subprocess.Popen(
                    [MPD, "--no-daemon", "--stderr", str(config)],
                    stdout=log, stderr=subprocess.STDOUT,
                )
                try:
                    deadline = time.monotonic() + 10
                    while time.monotonic() < deadline:
                        if process.poll() is not None:
                            self.fail(f"MPD exited with {process.returncode}:\n{diagnostics()}")
                        client = socket.socket(socket.AF_UNIX)
                        client.settimeout(5)
                        try:
                            client.connect(str(socket_path))
                            return process, client
                        except (FileNotFoundError, ConnectionRefusedError):
                            client.close()
                            time.sleep(0.05)
                        except BaseException:
                            client.close()
                            raise
                    self.fail(f"MPD did not start:\n{diagnostics()}")
                except BaseException:
                    if process.poll() is None:
                        process.kill()
                    process.wait()
                    raise

            def command(stream, text, expect_error=False):
                stream.write((text + "\n").encode())
                lines = []
                while True:
                    line = stream.readline().decode().rstrip("\n")
                    if line == "OK":
                        if expect_error:
                            self.fail(f"{text}: expected an error\n{diagnostics()}")
                        return lines
                    if line.startswith("ACK") and expect_error:
                        self.assertIn("Audio output not in this partition", line)
                        return lines
                    if not line or line.startswith("ACK"):
                        self.fail(f"{text}: {line!r}\n{diagnostics()}")
                    lines.append(line)

            def check(stream, partition, repeat, random):
                command(stream, f"partition {partition}")
                status = command(stream, "status")
                self.assertIn(f"repeat: {repeat}", status, diagnostics())
                self.assertIn(f"random: {random}", status, diagnostics())

            with log_path.open("w+") as log:
                for restart in (False, True):
                    if restart and saved_enabled:
                        write_config("no")
                    process = None
                    try:
                        process, client = start(log)
                        with client, client.makefile("rwb", buffering=0) as stream:
                            greeting = stream.readline()
                            self.assertTrue(greeting.startswith(b"OK MPD"),
                                            f"Invalid greeting: {greeting!r}\n{diagnostics()}")
                            if not restart:
                                command(stream, "repeat 1")
                                command(stream, "random 0")
                                command(stream, "partition other")
                                command(stream, "repeat 0")
                                command(stream, "random 1")
                                command(stream, "enableoutput 0" if saved_enabled
                                        else "disableoutput 0")
                            check(stream, "default", 1, 0)
                            # A disabled output is still owned by the other partition.
                            command(stream, "disableoutput 0", expect_error=True)
                            check(stream, "other", 0, 1)
                            output = command(stream, "outputs")
                            self.assertIn("outputname: null", output, diagnostics())
                            expected = 0 if restart or not saved_enabled else 1
                            self.assertIn(f"outputenabled: {expected}", output,
                                          diagnostics())
                            # disableoutput rejects outputs owned by another partition.
                            if restart:
                                command(stream, "disableoutput 0")
                    except OSError as error:
                        self.fail(f"MPD communication failed: {error}\n{diagnostics()}")
                    finally:
                        if process is not None:
                            if process.poll() is None:
                                process.terminate()
                            try:
                                process.wait(timeout=10)
                            except subprocess.TimeoutExpired:
                                process.kill()
                                process.wait()
                                self.fail(f"MPD did not stop:\n{diagnostics()}")
                            self.assertEqual(process.returncode, 0, diagnostics())
                    if not restart:
                        state = (directory / "otherstate").read_text()
                        self.assertIn(f"audio_device_state:{int(saved_enabled)}:null", state)


if __name__ == "__main__":
    unittest.main()
