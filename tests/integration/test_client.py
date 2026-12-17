#!/usr/bin/env python3
"""End-to-end tests of bin/client (M5).

Usage: python3 tests/integration/test_client.py bin/client bin/server
   or: make test-client

Runs the real client against the real server. The worker is fake (Peer, from
test_server.py), so a job can be made to fail, time out or lose its worker on
demand. One group uses a fake server instead, to send damaged replies.
Needs only python3. TCP 50001 must be free, so stop any running server first.
"""
import os
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time

from test_server import (ACK, CANCEL_REQ, CANCELLED, CLIENT, COMPLETED, ERROR,
                         HELLO, JOB_RESULT, JOB_STARTED,
                         JOB_STATUS, JOB_SUBMIT, LIST_RESP, RUNNING, TCP_PORT,
                         WORKER, Peer, packet, result)

CLIENT_PATH = SERVER_PATH = None  # set in main
CLIENT_FAILED, CTRL_C = 125, 130  # exit codes of "client submit"
failure_count = 0


# ---- helpers ---------------------------------------------------------------

def check(name, got, want):
    global failure_count
    if got == want:
        print("ok  ", name)
    else:
        failure_count += 1
        print("BAD  %s\n   got   %.600r\n   want  %.600r" % (name, got, want))


def check_contains(name, got_code, got_text, want_code, want_text):
    """For error messages: the exact wording around want_text may change."""
    if got_code == want_code and want_text in got_text and \
            "Sanitizer" not in got_text:
        check(name, True, True)
    else:
        check(name, (got_code, got_text), (want_code, "..." + want_text + "..."))


def start_client(*args, folder=None, stdout=subprocess.PIPE):
    return subprocess.Popen([CLIENT_PATH, *map(str, args)], cwd=folder,
                            stdout=stdout, stderr=subprocess.PIPE)


def finish_client(process):
    """Wait for the client: (exit code, stdout bytes, stderr text)."""
    output, errors = process.communicate(timeout=30)
    return process.returncode, output, errors.decode("utf8", "replace")


def run_client(*args, **options):
    return finish_client(start_client(*args, **options))


def write_file(path, data):
    with open(path, "wb") as file:
        file.write(data)


class Server:
    """The real server, running in its own temporary folder."""

    def __enter__(self):
        self.folder = tempfile.TemporaryDirectory()
        self.process = subprocess.Popen([SERVER_PATH], cwd=self.folder.name,
                                        stderr=subprocess.DEVNULL)
        for _ in range(100):
            if self.process.poll() is not None:
                sys.exit("the server did not start; is port %d in use?"
                         % TCP_PORT)
            try:
                socket.create_connection(("127.0.0.1", TCP_PORT)).close()
                return self
            except ConnectionRefusedError:
                time.sleep(0.05)
        sys.exit("the server is not listening on port %d" % TCP_PORT)

    def __exit__(self, *_):
        self.process.kill()
        self.process.wait()
        self.folder.cleanup()


def connect(role):
    peer = Peer()
    peer.hello(role)
    return peer


# ---- command line and task.cfg: no server is running ------------------------

def test_command_line():
    for args in ([], ["submit"], ["submit", "a", "b"], ["list", "extra"],
                 ["--server"], ["--server", "1.2.3.4"], ["dance", "7"]):
        code, _, errors = run_client(*args)
        check_contains("usage: client " + " ".join(args), code, errors, 2,
                       "usage:")
    for job_id in ("abc", "-1", "0", "", "4294967296", "9" * 30):
        code, _, errors = run_client("status", job_id)
        check_contains("bad job id %r" % job_id, code, errors, 2,
                       "not a valid job id")
    code, _, errors = run_client("--server", "localhost", "list")
    check_contains("server must be an IP", code, errors, 1, "not an IP address")
    code, _, errors = run_client("list")
    check_contains("no server running", code, errors, 1, "Connection refused")


def test_bad_task_files(job_folder):
    """Each is refused with one line, before connecting."""
    cfg_path = os.path.join(job_folder, "task.cfg")
    seventeen = b",".join(b"file%d" % i for i in range(17))
    cases = [
        ("no CMD", b"Timeout = 5\n", "has no CMD"),
        ("empty file", b"", "has no CMD"),
        ("empty CMD", b"CMD =\n", "line 1: CMD is empty"),
        ("no separator", b"# hi\n\nCMD x\n", "line 3: expected KEY = value"),
        ("misspelled key", b"CMD=x\nInput=a.txt\n", "line 2: unknown key"),
        ("CMD twice", b"CMD=x\nCMD=y\n", "line 2: CMD is given twice"),
        ("missing input", b"CMD=x\nInputs=nope\n", "No such file"),
        ("folder as input", b"CMD=x\nInputs=folder\n", "not a regular file"),
        ("input over 64 MiB", b"CMD=x\nInputs=too_big\n", "is over 67108864"),
        ("path as input", b"CMD=x\nInputs=../a.txt\n", "plain file names"),
        ("input ..", b"CMD=x\nInputs=..\n", "plain file names"),
        ("task.cfg as input", b"CMD=x\nInputs=task.cfg\n", "always sent"),
        ("input twice", b"CMD=x\nInputs=a.txt, a.txt\n", "listed twice"),
        ("trailing comma", b"CMD=x\nInputs=a.txt,\n", "empty file name"),
        ("long name", b"CMD=x\nInputs=" + b"n" * 256, "name too long"),
        ("17 inputs", b"CMD=x\nInputs=" + seventeen, "too many files"),
        ("binary file", b"CMD=x\0\n", "not a plain text file"),
        ("over 4096 bytes", b"CMD=x\n" + b"#" * 4091, "is over 4096 bytes"),
    ]
    for timeout in (b"0", b"-1", b"5s", b"", b"000", b"1234567890"):
        cases.append(("Timeout=" + timeout.decode(),
                      b"CMD=x\nTimeout=" + timeout + b"\n", "Timeout must be"))
    for name, text, message in cases:
        write_file(cfg_path, text)
        code, _, errors = run_client("submit", cfg_path)
        check_contains("bad task.cfg: " + name, code, errors, CLIENT_FAILED,
                       message)

    code, _, errors = run_client("submit", job_folder + "/none.cfg")
    check_contains("no such task file", code, errors, CLIENT_FAILED,
                   "cannot open")
    write_file(cfg_path, b"CMD=x\n" + b"#" * 4090)
    code, _, errors = run_client("submit", cfg_path)
    check_contains("exactly 4096 bytes is fine", code, errors, CLIENT_FAILED,
                   "Connection refused")


# ---- list, status, cancel ---------------------------------------------------

def test_list():
    with Server():
        check("list: no jobs", run_client("list"), (0, b"no jobs\n", ""))
        submitter = connect(CLIENT)
        worker1, worker2 = connect(WORKER), connect(WORKER)

        completed = submitter.submit(b"CMD=echo done\n")
        worker1.take_job()
        worker1.finish(completed)
        submitter.recv()
        failed = submitter.submit(b"CMD=false\n")
        worker2.take_job()
        worker2.finish(failed, 1)
        submitter.recv()
        running = submitter.submit(b"CMD=sort big.txt\n")
        worker1.take_job()
        worker1.send(JOB_STARTED, running)
        assigned = submitter.submit(b"CMD=sleep 5\n")
        worker2.take_job()
        queued = submitter.submit(b"CMD=echo \x1b[31mred\n")  # a color code
        cancelled = submitter.submit(b"CMD=" + b"x" * 100 + b"\n")
        submitter.send(CANCEL_REQ, cancelled)
        submitter.recv()
        submitter.recv()
        time.sleep(0.2)

        code, output, errors = run_client("list")
        rows = [line.split(None, 3) for line in output.decode().splitlines()]
        check("list: every job state", (code, rows, errors), (0, [
            ["JOB", "STATE", "WORKER", "COMMAND"],
            [str(completed), "COMPLETED", "-", "echo done"],
            [str(failed), "FAILED", "-", "false"],
            [str(running), "RUNNING", str(worker1.id), "sort big.txt"],
            [str(assigned), "ASSIGNED", str(worker2.id), "sleep 5"],
            [str(queued), "QUEUED", "-", "echo ?[31mred"],
            [str(cancelled), "CANCELLED", "-", "x" * 64]], ""))
        for _ in range(250):
            submitter.submit(b"CMD=" + b"y" * 64 + b"\n")
        code, output, _ = run_client("list")
        check("list: full table of 256 jobs", (code, output.count(b"\n")),
              (0, 257))


def test_status_and_cancel():
    with Server():
        submitter = connect(CLIENT)
        job = submitter.submit()
        check("status: queued", run_client("status", job),
              (0, b"", "job 1: QUEUED\n"))
        check("cancel: queued", run_client("cancel", job),
              (0, b"job 1: CANCELLED\n", ""))
        check("cancel: the submitter is told", submitter.recv(),
              (JOB_STATUS, job, bytes([CANCELLED]) + bytes(13)))
        check("status: cancelled", run_client("status", job),
              (0, b"", "job 1: CANCELLED\n"))
        for command in ("status", "cancel"):
            code, _, errors = run_client(command, 99)
            check_contains(command + ": unknown job", code, errors, 1,
                           "NO_SUCH_JOB")

        worker = connect(WORKER)
        job = submitter.submit()
        worker.take_job()
        check("status: assigned", run_client("status", job),
              (0, b"", "job 2: ASSIGNED\n"))
        worker.send(JOB_STARTED, job)
        time.sleep(0.2)
        check("status: running", run_client("status", job),
              (0, b"", "job 2: RUNNING\n"))
        code, _, errors = run_client("cancel", job)
        check_contains("cancel: running", code, errors, 1, "NOT_CANCELLABLE")
        worker.send(JOB_RESULT, job, result(0, 6, b"hello\n", b"careful\n"))
        submitter.recv()
        check("status: completed, output cut off", run_client("status", job),
              (0, b"hello\n", "careful\n"
               "job 2: stdout was cut off at 65536 bytes\n"
               "job 2: stderr was cut off at 65536 bytes\n"
               "job 2: COMPLETED (exit code 0)\n"))


# ---- submit -----------------------------------------------------------------

def submitted(job):
    return ("job %d: submitted, waiting for the result (Ctrl-C stops the "
            "waiting, not the job)\njob %d: QUEUED\n" % (job, job))


def test_submit_uploads(job_folder):
    cfg_path = os.path.join(job_folder, "task.cfg")
    files = {b"a.txt": b"alpha\n", b"empty": b"", b"one_chunk": b"z" * 32768,
             b"big.bin": os.urandom(3 * 1024 * 1024 + 17)}
    for name, data in files.items():
        write_file(os.path.join(job_folder, name.decode()), data)
    with Server():
        worker = connect(WORKER)
        text = (b"# sort it\r\nCMD = cat a.txt\r\n\r\n"
                b"Inputs: a.txt , empty,one_chunk, big.bin\r\nTimeout = 007\r\n")
        write_file(cfg_path, text)
        client = start_client("submit", cfg_path)
        check("submit: worker gets the same bytes",
              worker.take_job() == (1, text, files), True)
        time.sleep(0.3)
        check("submit: waits while the job runs", client.poll(), None)
        worker.finish(1, 0, 0, b"hi\n")
        check("submit: completed", finish_client(client),
              (0, b"hi\n", submitted(1) + "job 1: COMPLETED (exit code 0)\n"))

        write_file(cfg_path, b"CMD=true")
        client = start_client("submit", "task.cfg", folder=job_folder)
        check("submit: no inputs, from the job's own folder",
              worker.take_job(), (2, b"CMD=true", {}))
        worker.finish(2)
        finish_client(client)

        sixteen = [b"file%d" % i for i in range(16)]
        write_file(cfg_path, b"CMD=x\nInputs=" + b",".join(sixteen))
        client = start_client("submit", cfg_path)
        check("submit: 16 inputs", list(worker.take_job()[2]), sixteen)
        worker.finish(3)
        finish_client(client)

        write_file(cfg_path, b"CMD=x\nInputs=largest\n")
        client = start_client("submit", cfg_path)
        check("submit: 64 MiB input", len(worker.take_job()[2][b"largest"]),
              64 * 1024 * 1024)
        worker.finish(4)
        finish_client(client)


def test_submit_results(job_folder):
    cfg_path = os.path.join(job_folder, "task.cfg")
    write_file(cfg_path, b"CMD=true\n")
    binary = bytes(range(256)) * 256
    cases = [  # name, worker's result, exit code, stdout, rest of stderr
        ("exit 3", (3, 0, b"part", b"oops\n"), 3, b"part",
         "\noops\njob %d: FAILED (exit code 3)\n"),
        ("exit 255", (255,), 255, b"", "job %d: FAILED (exit code 255)\n"),
        ("exit 256 must not become 0", (256,), 1, b"",
         "job %d: FAILED (exit code 256)\n"),
        ("exit -1", (-1,), 1, b"", "job %d: FAILED (exit code -1)\n"),
        ("timed out", (124, 1), 124, b"", "job %d: FAILED (timed out)\n"),
        ("64 KiB of binary output", (0, 0, binary), 0, binary,
         "\njob %d: COMPLETED (exit code 0)\n"),
    ]
    with Server():
        worker = connect(WORKER)
        for job, (name, outcome, code, output, ending) in enumerate(cases, 1):
            client = start_client("submit", cfg_path)
            worker.take_job()
            worker.finish(job, *outcome)
            check("submit: " + name, finish_client(client),
                  (code, output, submitted(job) + ending % job))


def test_submit_interruptions(job_folder):
    cfg_path = os.path.join(job_folder, "task.cfg")
    write_file(cfg_path, b"CMD=true\n")
    with Server() as server:
        worker = connect(WORKER)
        client = start_client("submit", cfg_path)
        worker.take_job()
        worker.close()
        time.sleep(0.2)
        check("worker lost: client keeps waiting", client.poll(), None)
        worker = connect(WORKER)
        worker.take_job()
        worker.finish(1, 0, 0, b"second try\n")
        check("worker lost: result from the next worker",
              finish_client(client), (0, b"second try\n", submitted(1) +
                                      "job 1: COMPLETED (exit code 0)\n"))

        client = start_client("submit", cfg_path)
        worker.take_job()
        time.sleep(0.2)
        client.send_signal(signal.SIGINT)
        code, _, errors = finish_client(client)
        check_contains("Ctrl-C: says how to check on the job", code, errors,
                       CTRL_C, "client --server 127.0.0.1 status 2")
        worker.finish(2, 0, 0, b"late\n")
        time.sleep(0.2)
        check("Ctrl-C: the job carries on", run_client("status", 2),
              (0, b"late\n", "job 2: COMPLETED (exit code 0)\n"))

        busy = start_client("submit", cfg_path)
        worker.take_job()
        client = start_client("submit", cfg_path)
        time.sleep(0.3)
        run_client("cancel", 4)
        check("cancelled from another terminal", finish_client(client),
              (CLIENT_FAILED, b"", submitted(4) + "job 4: CANCELLED\n"))
        worker.finish(3)
        finish_client(busy)

        with open("/dev/full", "wb") as full_disk:
            client = start_client("submit", cfg_path, stdout=full_disk)
            worker.take_job()
            worker.finish(5, 0, 0, b"lost\n")
            code, _, errors = finish_client(client)
        check_contains("disk full", code, errors, CLIENT_FAILED,
                       "could not write the job's output")

        client = start_client("submit", cfg_path)
        worker.take_job()
        server.process.kill()
        code, _, errors = finish_client(client)
        check_contains("server killed while waiting", code, errors,
                       CLIENT_FAILED, "connection lost")


# ---- damaged replies, from a fake server -------------------------------------

def test_damaged_replies(job_folder):
    """The client must stop with a message: never crash, hang or guess."""
    final = bytes([COMPLETED])
    entry = struct.pack(">IBIH", 1, RUNNING, 1, 2) + b"ls"
    full_error = struct.pack(">BHH", HELLO, 10, 4) + b"full"
    hello_ack = packet(ACK, 0, struct.pack(">BI", HELLO, 0))
    corrupt = bytearray(hello_ack)
    corrupt[-1] ^= 1
    list_cases = [  # (name, reply to HELLO, reply to LIST_REQ, message)
        ("hangs up", b"", None, "connection lost"),
        ("bad checksum", bytes(corrupt), None, "reply damaged"),
        ("not our protocol", b"HTTP/1.1 400 Bad Request\r\n\r\n", None,
         "reply damaged"),
        ("empty ACK", packet(ACK), None, "not for our HELLO"),
        ("server full", packet(ERROR, 0, full_error), None,
         "SERVER_FULL: full"),
        ("ERROR with a false length",
         packet(ERROR, 0, b"\x01\0\x0a\xff\xffhi"), None, "malformed error"),
        ("wrong reply type", hello_ack, packet(JOB_STATUS, 0, b"\x01"),
         "expected LIST_RESP from the server, got JOB_STATUS"),
        ("empty list packet", hello_ack, packet(LIST_RESP), "malformed job list"),
        ("list count too high", hello_ack,
         packet(LIST_RESP, 0, b"\0\x02" + entry), "malformed job list"),
        ("list cut short", hello_ack,
         packet(LIST_RESP, 0, b"\0\x01" + entry[:7]), "malformed job list"),
        ("list with a false length", hello_ack,
         packet(LIST_RESP, 0, b"\0\x01" + entry[:9] + b"\xff\xffls"),
         "malformed job list"),
    ]
    cases = [("list", *case) for case in list_cases]
    for name, payload in (
            ("empty status", b""), ("final, but no result", final),
            ("running, with extra bytes", bytes([RUNNING, 0])),
            ("cut inside the exit code", final + bytes(3)),
            ("false stdout length", final + bytes(5) + b"\xff\xff\xff\xffhi"),
            ("no stderr length", final + bytes(8) + b"\x02hi\0"),
            ("stderr cut short", final + result(0, 0, b"", b"abc")[:-1]),
            ("extra bytes at the end", final + result() + b"x")):
        cases.append(("status", name, hello_ack, packet(JOB_STATUS, 7, payload),
                      "malformed job status"))
    cases.append(("cancel", "ACK for another request", hello_ack,
                  packet(ACK, 7, struct.pack(">BI", JOB_SUBMIT, 7)),
                  "not for our CANCEL_REQ"))

    with socket.socket() as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(("127.0.0.1", TCP_PORT))
        listener.listen()
        for command, name, hello_reply, reply, message in cases:
            client = start_client(*([command] if command == "list"
                                    else [command, 7]))
            connection, _ = listener.accept()
            connection.recv(1000)
            connection.sendall(hello_reply)
            if reply is not None:
                connection.recv(1000)
                connection.sendall(reply)
            connection.shutdown(socket.SHUT_WR)
            code, _, errors = finish_client(client)
            connection.close()
            check_contains("damaged reply: %s: %s" % (command, name), code,
                           errors, 1, message)

        # The server gives up during an upload. Its reason must still show.
        cfg_path = os.path.join(job_folder, "task.cfg")
        write_file(cfg_path, b"CMD=x\nInputs=largest\n")
        for name, reply, message in (
                ("hangs up", b"", "could not send"),
                ("sends an ERROR", packet(ERROR, 0, full_error),
                 "SERVER_FULL: full")):
            client = start_client("submit", cfg_path)
            connection, _ = listener.accept()
            connection.recv(1000)
            connection.sendall(hello_ack)
            connection.recv(100000)
            if reply:
                connection.sendall(reply)
                connection.shutdown(socket.SHUT_WR)
                while connection.recv(1 << 20):
                    pass
            connection.close()
            code, _, errors = finish_client(client)
            check_contains("mid-upload, server " + name, code, errors,
                           CLIENT_FAILED, message)


def main():
    with tempfile.TemporaryDirectory() as folder:
        job_folder = os.path.join(folder, "a job")  # a space, on purpose
        os.makedirs(os.path.join(job_folder, "folder"))
        write_file(os.path.join(job_folder, "a.txt"), b"alpha\n")
        for i in range(17):
            write_file(os.path.join(job_folder, "file%d" % i), b"x")
        for name, size in (("largest", 64 * 1024 * 1024),
                           ("too_big", 64 * 1024 * 1024 + 1)):
            with open(os.path.join(job_folder, name), "wb") as file:
                file.truncate(size)

        test_command_line()
        test_bad_task_files(job_folder)
        test_list()
        test_status_and_cancel()
        test_submit_uploads(job_folder)
        test_submit_results(job_folder)
        test_submit_interruptions(job_folder)
        test_damaged_replies(job_folder)
    print("failures:", failure_count)
    return 1 if failure_count else 0


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("usage: test_client.py path/to/client path/to/server")
    CLIENT_PATH, SERVER_PATH = map(os.path.abspath, sys.argv[1:])
    sys.exit(main())
