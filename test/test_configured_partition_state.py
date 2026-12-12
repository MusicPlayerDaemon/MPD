#!/usr/bin/env python3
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
        self.check_restart(saved_enabled=False, global_state=True)

    def test_configured_disabled_overrides_saved_enabled(self):
        self.check_restart(saved_enabled=True, global_state=False)

    def check_restart(self, saved_enabled, global_state):
        with tempfile.TemporaryDirectory(prefix="mpd-partition-") as tmp:
            directory = pathlib.Path(tmp)
            socket_path = directory / "socket"
            config = directory / "mpd.conf"
            log_path = directory / "mpd.log"
            default_state = directory / "default-state"
            partition_state = directory / "saved-state"
            base_config = f'bind_to_address "{socket_path}"\n'
            if global_state:
                base_config += f'state_file "{default_state}"\n'

            def write_config(enabled):
                config.write_text(
                    base_config
                    + 'audio_output {\n type "null"\n name "saved"\n'
                    f' enabled "{enabled}"\n}}\n'
                    'audio_output {\n type "null"\n name "transient"\n}\n'
                    'partition {\n name "other room"\n output "saved"\n'
                    f' state_file "{partition_state}"\n}}\n'
                    'partition {\n name "transient"\n output "transient"\n}\n'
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
                command(stream, f'partition "{partition}"')
                status = command(stream, "status")
                self.assertIn(f"repeat: {repeat}", status, diagnostics())
                self.assertIn(f"random: {random}", status, diagnostics())

            def check_output(stream, name, enabled):
                outputs = "\n".join(command(stream, "outputs"))
                self.assertIn(f"outputname: {name}\nplugin: null\noutputenabled: {int(enabled)}",
                              outputs, diagnostics())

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
                                command(stream, "newpartition runtime")
                                command(stream, 'partition "other room"')
                                command(stream, "random 1")
                                if not saved_enabled:
                                    command(stream, "disableoutput 0")
                                command(stream, "partition transient")
                                command(stream, "repeat 1")
                            else:
                                self.assertNotIn("partition: runtime",
                                                 command(stream, "listpartitions"))

                            check(stream, "default", int(not restart or global_state), 0)
                            # Disabled outputs still belong to their partition.
                            command(stream, "disableoutput 0", expect_error=True)
                            command(stream, "disableoutput 1", expect_error=True)
                            check(stream, "transient", int(not restart), 0)
                            check_output(stream, "transient", True)
                            check(stream, "other room", 0, 1)
                            check_output(stream, "saved", saved_enabled and not restart)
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
                        self.assertEqual(default_state.exists(), global_state)
                        # The "transient" partition has no state_file, so it
                        # must not create one of its own.
                        expected = {"mpd.conf", "mpd.log", "socket", "saved-state"}
                        if global_state:
                            expected.add("default-state")
                        self.assertEqual({p.name for p in directory.iterdir()}, expected)
                        state = partition_state.read_text()
                        self.assertIn(f"audio_device_state:{int(saved_enabled)}:saved\n", state)

    def test_conflicting_config_rejected(self):
        with tempfile.TemporaryDirectory(prefix="mpd-partition-") as tmp:
            directory = pathlib.Path(tmp)
            config = directory / "mpd.conf"
            path = directory / "shared-state"
            first = f'partition {{\n name "one"\n state_file "{path}"\n}}\n'
            state_conflict = "is used by more than one partition"
            # The writer's fallback temporary file for "x" is "x.tmp".
            state = directory / "state"
            state_tmp = directory / "state.tmp"
            tmp_conflict = (f'State file "{state_tmp}" is the temporary file'
                            f' of state file "{state}"')

            def partition(name, state_file):
                return f'partition {{\n name "{name}"\n state_file "{state_file}"\n}}\n'

            for blocks, error in (
                (f'state_file "{path}"\n' + first, state_conflict),
                (first + partition("two", path), state_conflict),
                (first + 'partition {\n name "one"\n}\n', 'Duplicate partition name'),
                ('partition {\n name "default"\n}\n', 'Duplicate partition name'),
                ('partition {\n name "one"\n output "out"\n output "out"\n}\n',
                 '"output" is duplicate'),
                (f'state_file "{state_tmp}"\n' + partition("one", state), tmp_conflict),
                (f'state_file "{state}"\n' + partition("one", state_tmp), tmp_conflict),
                (partition("one", state) + partition("two", state_tmp), tmp_conflict),
                (partition("one", state_tmp) + partition("two", state), tmp_conflict),
            ):
                with self.subTest(blocks=blocks):
                    config.write_text(
                        f'bind_to_address "{directory / "socket"}"\n'
                        'audio_output {\n type "null"\n name "out"\n}\n' + blocks)
                    result = subprocess.run([MPD, "--no-daemon", "--stderr", str(config)],
                                            capture_output=True, text=True, timeout=10)
                    self.assertNotEqual(result.returncode, 0, result.stderr)
                    self.assertIn(error, result.stderr)
                    for p in (path, state, state_tmp):
                        self.assertFalse(p.exists())

    def test_distinct_state_paths_accepted(self):
        with tempfile.TemporaryDirectory(prefix="mpd-partition-") as tmp:
            directory = pathlib.Path(tmp)
            config = directory / "mpd.conf"
            socket_path = directory / "socket"
            # Neither is the other's temporary file, and a lone
            # ".tmp" name must not conflict with itself.
            paths = [directory / "state", directory / "state.tmp.tmp",
                     directory / "solo.tmp"]
            config.write_text(
                f'bind_to_address "{socket_path}"\n'
                f'state_file "{paths[0]}"\n'
                'audio_output {\n type "null"\n name "out"\n}\n'
                + "".join(f'partition {{\n name "p{i}"\n state_file "{p}"\n}}\n'
                          for i, p in enumerate(paths[1:])))
            process = subprocess.Popen([MPD, "--no-daemon", "--stderr", str(config)],
                                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                       text=True)
            try:
                # The greeting is sent only after state files are loaded.
                deadline = time.monotonic() + 10
                greeting = b""
                while not greeting and time.monotonic() < deadline:
                    if process.poll() is not None:
                        break
                    with socket.socket(socket.AF_UNIX) as client:
                        client.settimeout(5)
                        try:
                            client.connect(str(socket_path))
                            greeting = client.recv(64)
                        except (FileNotFoundError, ConnectionRefusedError):
                            time.sleep(0.05)
                self.assertTrue(greeting.startswith(b"OK MPD"), greeting)
            finally:
                if process.poll() is None:
                    process.terminate()
                output = process.communicate(timeout=10)[0]
            self.assertEqual(process.returncode, 0, output)
            for p in paths:
                self.assertTrue(p.exists(), output)

if __name__ == "__main__":
    unittest.main()
