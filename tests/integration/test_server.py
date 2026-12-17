#!/usr/bin/env python3
"""End-to-end tests of bin/server against scripted fake peers (M3).

Usage: python3 tests/integration/test_server.py bin/server   (make test-server)

Needs only the standard library. The packets here are built from
docs/protocol.md with struct and zlib.crc32, not from our C headers, so they
also check the wire format. The real worker and client are not needed.
TCP 50001 must be free; each test runs its own server in a temp directory.
"""
import os
import re
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

TCP_PORT, UDP_PORT = 50001, 50000
MAX_JOBS, MAX_WORKERS, CHUNK = 256, 32, 32768
WORKER, CLIENT = 1, 2

HELLO, ACK, ERROR = 0x01, 0x02, 0x03
JOB_SUBMIT, STATUS_REQ, LIST_REQ, CANCEL_REQ = 0x10, 0x11, 0x12, 0x13
JOB_STATUS, LIST_RESP = 0x20, 0x21
JOB_ASSIGN, JOB_STARTED, JOB_RESULT = 0x30, 0x31, 0x32
FILE_BEGIN, FILE_DATA = 0x40, 0x41
SERVER_HERE = 0x50

QUEUED, ASSIGNED, RUNNING, COMPLETED, FAILED, CANCELLED = range(1, 7)
(BAD_MAGIC, BAD_VERSION, BAD_CRC, BAD_TYPE, BAD_PAYLOAD, TOO_LARGE, BAD_CFG,
 NO_SUCH_JOB, NOT_CANCELLABLE, SERVER_FULL) = range(1, 11)

SERVER = None  # set in main


def packet(mtype, job_id=0, payload=b"", magic=0x4C54, version=1):
    def head(crc):
        return struct.pack(">HBBIII", magic, version, mtype, job_id,
                           len(payload), crc)
    return head(zlib.crc32(head(0) + payload)) + payload


def result(code=0, flags=0, out=b"", err=b""):
    return (struct.pack(">iBI", code, flags, len(out)) + out +
            struct.pack(">I", len(err)) + err)


def wire_str(s):
    return struct.pack(">H", len(s)) + s


class Peer:
    def __init__(self, timeout=5):
        self.s = socket.create_connection(("127.0.0.1", TCP_PORT), timeout)
        self.id = None

    def hello(self, role):
        self.send(HELLO, 0, bytes([role]) + wire_str(b"fake-host"))
        mtype, _, p = self.recv()
        assert mtype == ACK and p[0] == HELLO, (mtype, p)
        self.id = struct.unpack(">I", p[1:])[0]

    def send(self, mtype, job_id=0, payload=b""):
        self.s.sendall(packet(mtype, job_id, payload))

    def exactly(self, n):
        buf = bytearray()
        while len(buf) < n:
            part = self.s.recv(min(n - len(buf), 1 << 20))
            if not part:
                raise EOFError
            buf += part
        return bytes(buf)

    def recv(self):
        raw = self.exactly(16)
        magic, ver, mtype, job, n, crc = struct.unpack(">HBBIII", raw)
        payload = self.exactly(n)
        assert (magic, ver) == (0x4C54, 1)
        assert crc == zlib.crc32(raw[:12] + bytes(4) + payload), "bad CRC"
        return mtype, job, payload

    def closed(self):
        """True once the server has closed this connection."""
        try:
            return self.s.recv(1) == b""
        except ConnectionResetError:
            return True

    def quiet(self, seconds=0.3):
        """True if nothing arrives for a while."""
        self.s.settimeout(seconds)
        try:
            self.s.recv(1, socket.MSG_PEEK)
            return False
        except socket.timeout:
            return True
        finally:
            self.s.settimeout(5)

    def close(self):
        self.s.close()

    # client side
    def submit_raw(self, n_files, cfg):
        self.send(JOB_SUBMIT, 0, struct.pack(">HI", n_files, len(cfg)) + cfg)

    def send_file(self, name, data, chunk=CHUNK):
        self.send(FILE_BEGIN, 0, struct.pack(">I", len(data)) + wire_str(name))
        for i in range(0, len(data), chunk):
            self.send(FILE_DATA, 0, data[i:i + chunk])

    def submit(self, cfg=b"CMD=true\n", files=()):
        self.submit_raw(len(files), cfg)
        for name, data in files:
            self.send_file(name, data)
        mtype, job, p = self.recv()
        assert mtype == ACK and p == struct.pack(">BI", JOB_SUBMIT, job), \
            (mtype, p)
        assert self.recv() == (JOB_STATUS, job, bytes([QUEUED]))
        return job

    def error(self):
        mtype, _, p = self.recv()
        assert mtype == ERROR, (mtype, p)
        assert len(p) == 5 + struct.unpack(">H", p[3:5])[0]
        return p[0], struct.unpack(">H", p[1:3])[0]

    def status(self, job):
        self.send(STATUS_REQ, job)
        mtype, j, p = self.recv()
        assert (mtype, j) == (JOB_STATUS, job), (mtype, j, p)
        return p

    def list(self):
        self.send(LIST_REQ)
        mtype, _, p = self.recv()
        assert mtype == LIST_RESP
        jobs, off = [], 2
        for _ in range(struct.unpack(">H", p[:2])[0]):
            job, state, worker, n = struct.unpack(">IBIH", p[off:off + 11])
            jobs.append((job, state, worker, p[off + 11:off + 11 + n]))
            off += 11 + n
        assert off == len(p)
        return jobs

    # worker side
    def take_job(self):
        """Receive JOB_ASSIGN and its files: (job_id, cfg, {name: data})."""
        mtype, job, p = self.recv()
        assert mtype == JOB_ASSIGN, mtype
        n, cfg_len = struct.unpack(">HI", p[:6])
        assert len(p) == 6 + cfg_len
        files = {}
        for _ in range(n):
            mtype, j, b = self.recv()
            assert (mtype, j) == (FILE_BEGIN, job)
            size, data = struct.unpack(">I", b[:4])[0], bytearray()
            while len(data) < size:
                mtype, j, d = self.recv()
                assert (mtype, j) == (FILE_DATA, job) and 1 <= len(d) <= CHUNK
                data += d
            files[b[6:]] = bytes(data)
        return job, p[6:], files

    def finish(self, job, *args, **kw):
        self.send(JOB_STARTED, job)
        self.send(JOB_RESULT, job, result(*args, **kw))


class ServerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.peers = []
        self.log = open(os.path.join(self.tmp.name, "log"), "w+")
        self.start()

    def start(self):
        self.proc = subprocess.Popen([SERVER], cwd=self.tmp.name,
                                     stderr=self.log)
        for _ in range(100):
            if "listening" in self.read_log():
                return
            self.assertIsNone(self.proc.poll(), "server died: " +
                              self.read_log())
            time.sleep(0.02)
        self.fail("server did not start")

    def read_log(self):
        with open(self.log.name) as f:
            return f.read()

    def stop(self):
        self.proc.send_signal(signal.SIGTERM)
        self.assertEqual(self.proc.wait(5), 0, self.read_log()[-4000:])

    def tearDown(self):
        for p in self.peers:
            p.close()
        try:
            if self.proc.poll() is None:
                self.stop()
                self.assertEqual(self.staged(), [])  # clean after shutdown
            else:
                self.fail("server exited early:\n" + self.read_log()[-4000:])
        finally:
            if self.proc.poll() is None:
                self.proc.kill()
                self.proc.wait()
            self.log.close()
            self.tmp.cleanup()

    def peer(self, role=None, **kw):
        p = Peer(**kw)
        self.peers.append(p)  # before HELLO, so a failure still closes it
        if role:
            p.hello(role)
        return p

    def staged(self):
        return sorted(os.listdir(os.path.join(self.tmp.name, "staging")))

    def eventually(self, check):
        for _ in range(100):
            if check():
                return
            time.sleep(0.02)
        self.fail("condition not met; server log:\n" + self.read_log()[-4000:])

    # ---- phase 0 ---------------------------------------------------------

    def test_beacon(self):
        u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.addCleanup(u.close)
        u.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        u.bind(("", UDP_PORT))
        u.settimeout(5)
        times = []
        while len(times) < 2:
            data, addr = u.recvfrom(100)
            if addr[0] != "127.0.0.1":
                continue  # the same beacon on a real interface
            self.assertEqual(data, packet(SERVER_HERE, 0,
                                          struct.pack(">H", TCP_PORT)))
            times.append(time.monotonic())
        self.assertAlmostEqual(times[1] - times[0], 2.0, delta=0.5)

    def test_hello(self):
        a, b = self.peer(WORKER), self.peer(WORKER)
        self.assertTrue(0 < a.id < b.id)
        self.assertEqual(self.peer(CLIENT).id, 0)

        p = self.peer()
        p.send(LIST_REQ)
        self.assertEqual(p.error(), (LIST_REQ, BAD_TYPE))
        self.assertTrue(p.closed())

        p = self.peer()
        p.send(HELLO, 0, b"\x09" + wire_str(b"x"))  # no such role
        self.assertEqual(p.error(), (HELLO, BAD_PAYLOAD))
        p.send(HELLO, 0, b"\x02" + wire_str(b"x"))  # still open: try again
        self.assertEqual(p.recv()[0], ACK)

    def test_worker_limit(self):
        for _ in range(MAX_WORKERS):
            self.peer(WORKER)
        p = self.peer()
        p.send(HELLO, 0, b"\x01" + wire_str(b"x"))
        self.assertEqual(p.error(), (HELLO, SERVER_FULL))
        self.assertTrue(p.closed())

    def test_silent_peer_is_dropped(self):
        p = self.peer(timeout=15)
        t = time.monotonic()
        self.assertTrue(p.closed())
        self.assertAlmostEqual(time.monotonic() - t, 10, delta=1.5)

    def test_bad_crc_and_magic(self):
        w, c = self.peer(WORKER), self.peer(CLIENT)
        job = c.submit()
        w.take_job()
        raw = bytearray(packet(JOB_RESULT, job, result()))
        raw[-1] ^= 1
        w.s.sendall(raw)
        self.assertEqual(w.error(), (JOB_RESULT, BAD_CRC))
        self.assertTrue(w.closed())
        self.assertEqual(c.status(job), bytes([QUEUED]))  # requeued

        p = self.peer(CLIENT)
        p.s.sendall(packet(LIST_REQ, magic=0x1234))
        self.assertTrue(p.closed())

    # ---- phases 1-4 ------------------------------------------------------

    def test_submit_to_result(self):
        files = [(b"big.bin", os.urandom(3 * 1024 * 1024 + 17)),
                 (b"empty", b""), (b"one chunk", b"z" * CHUNK)]
        cfg = b"CMD=cat big.bin\nInputs=big.bin, empty, one chunk\nTimeout=5\n"
        w, c = self.peer(WORKER), self.peer(CLIENT)
        job = c.submit(cfg, files)
        self.assertEqual(w.take_job(), (job, cfg, dict(files)))
        self.assertEqual(c.list(), [(job, ASSIGNED, w.id, b"cat big.bin")])
        w.send(JOB_STARTED, job)
        self.eventually(lambda: c.status(job) == bytes([RUNNING]))
        self.assertEqual(self.staged(), [str(job)])

        block = result(0, 0, b"o" * 65536, b"e" * 65536)
        w.send(JOB_RESULT, job, block)
        self.assertEqual(c.recv(), (JOB_STATUS, job, bytes([COMPLETED]) + block))
        self.assertEqual(self.staged(), [])
        self.assertEqual(c.status(job), bytes([COMPLETED]) + block)
        self.assertEqual(c.list(), [(job, COMPLETED, 0, b"cat big.bin")])

    def test_failures_are_reported(self):
        w, c = self.peer(WORKER), self.peer(CLIENT)
        for code, flags in ((3, 0), (-1, 0), (124, 1), (0, 1)):
            job = c.submit()
            w.take_job()
            w.finish(job, code, flags, err=b"no")
            self.assertEqual(c.recv(), (JOB_STATUS, job, bytes([FAILED]) +
                                        result(code, flags, err=b"no")))
        job = c.submit()  # result without JOB_STARTED: failed before fork()
        w.take_job()
        w.send(JOB_RESULT, job, result(1))
        self.assertEqual(c.recv(), (JOB_STATUS, job, bytes([FAILED]) + result(1)))

    def test_round_robin_and_fifo(self):
        ws = [self.peer(WORKER) for _ in range(3)]
        c = self.peer(CLIENT)
        jobs = [c.submit() for _ in range(6)]
        for w, job in zip(ws, jobs):
            self.assertEqual(w.take_job()[0], job)
        self.assertEqual([j[1] for j in c.list()], [ASSIGNED] * 3 + [QUEUED] * 3)
        self.assertTrue(ws[0].quiet())
        for w, done, nxt in ((ws[2], jobs[2], jobs[3]), (ws[0], jobs[0], jobs[4])):
            w.finish(done)
            self.assertEqual(c.recv()[:2], (JOB_STATUS, done))
            self.assertEqual(w.take_job()[0], nxt)  # oldest queued job
        late = self.peer(WORKER)  # joins mid-run and takes the last one
        self.assertEqual(late.take_job()[0], jobs[5])

    def test_submit_errors_keep_connection(self):
        c = self.peer(CLIENT)
        cases = [
            (1, b"Timeout=5\n", [(b"a", b"x" * 100)], JOB_SUBMIT, BAD_CFG),
            (1, b"CMD=x\n" + b"#" * 4096, [(b"a", b"x")], JOB_SUBMIT, BAD_CFG),
            (17, b"CMD=x\n", [(b"a", b"x")], JOB_SUBMIT, BAD_PAYLOAD),
            (2, b"CMD=x\n", [(b"../a", b"x"), (b"b", b"y")], FILE_BEGIN,
             BAD_PAYLOAD),
            (2, b"CMD=x\n", [(b"a", b"x"), (b"a", b"y")], FILE_BEGIN,
             BAD_PAYLOAD),
            (1, b"CMD=x\n", [(b"task.cfg", b"x")], FILE_BEGIN, BAD_PAYLOAD),
        ]
        for n, cfg, files, mtype, code in cases:
            with self.subTest(cfg=cfg[:12], files=files[0][0]):
                c.submit_raw(n, cfg)
                for f in files:
                    c.send_file(*f)
                self.assertEqual(c.error(), (mtype, code))  # exactly one
                self.assertEqual(c.list(), [])
                self.assertEqual(self.staged(), [])
        c.submit_raw(1, b"CMD=x\n")
        c.send(LIST_REQ)  # not allowed in the middle of an upload
        self.assertEqual(c.error(), (LIST_REQ, BAD_PAYLOAD))
        c.send(JOB_RESULT, 1, result())  # wrong role
        self.assertEqual(c.error(), (JOB_RESULT, BAD_TYPE))
        self.assertEqual(c.submit(), 1)  # failed submits used up no ids

    def test_too_large_file(self):
        c = self.peer(CLIENT)
        c.submit_raw(1, b"CMD=x\n")
        c.send(FILE_BEGIN, 0, struct.pack(">I", 64 * 1024 * 1024 + 1) +
               wire_str(b"a"))
        # The client hasn't noticed yet. It must still get the ERROR.
        for _ in range(20):
            c.send(FILE_DATA, 0, bytes(CHUNK))
        self.assertEqual(c.error(), (FILE_BEGIN, TOO_LARGE))
        self.assertTrue(c.closed())
        self.assertEqual(self.staged(), [])

    def test_stalled_upload_blocks_nobody(self):
        slow = self.peer(CLIENT)
        slow.submit_raw(1, b"CMD=x\n")
        slow.send(FILE_BEGIN, 0, struct.pack(">I", 64 * 1024 * 1024) +
                  wire_str(b"a"))
        slow.s.sendall(packet(FILE_DATA, 0, bytes(CHUNK))[:1000])
        w, c = self.peer(WORKER), self.peer(CLIENT)
        t = time.monotonic()
        job = c.submit()
        w.take_job()
        w.finish(job)
        c.recv()
        self.assertEqual(len(c.list()), 1)  # unfinished upload isn't listed
        self.assertLess(time.monotonic() - t, 1)
        slow.close()  # gives up: its staging directory goes away
        self.eventually(lambda: self.staged() == [])

    def test_stalled_worker_blocks_nobody(self):
        """A worker that stops reading a big file must not hold up others."""
        w1, w2 = self.peer(WORKER), self.peer(WORKER)
        c = self.peer(CLIENT)
        data = os.urandom(32 * 1024 * 1024)
        big = c.submit(b"CMD=x\n", [(b"f", data)])
        job = c.submit()
        self.assertEqual(w2.take_job()[0], job)
        w2.finish(job)
        self.assertEqual(c.recv()[:2], (JOB_STATUS, job))
        with open("/proc/%d/status" % self.proc.pid) as f:
            rss = int(re.search(r"VmRSS:\s+(\d+)", f.read()).group(1))
        with open(SERVER, "rb") as f:
            sanitized = b"__asan_init" in f.read()  # uses far more memory
        if not sanitized:
            self.assertLess(rss, 16 * 1024)  # kB: not buffered in memory
        self.assertEqual(w1.take_job(), (big, b"CMD=x\n", {b"f": data}))

    # ---- phase 5 ---------------------------------------------------------

    def test_worker_lost(self):
        data = os.urandom(8 * 1024 * 1024)
        c = self.peer(CLIENT)
        for stage in ("mid-file", "assigned", "running"):
            with self.subTest(stage=stage):
                w = self.peer(WORKER)
                job = c.submit(b"CMD=x\n", [(b"f", data)])
                other = c.submit()
                if stage == "mid-file":
                    w.exactly(100000)
                else:
                    self.assertEqual(w.take_job()[0], job)
                if stage == "running":
                    w.send(JOB_STARTED, job)
                w.close()
                self.eventually(lambda: c.status(job) == bytes([QUEUED]))
                w = self.peer(WORKER)
                # requeued at the head: before `other`, with its files intact
                self.assertEqual(w.take_job()[2], {b"f": data})
                w.finish(job)
                self.assertEqual(c.recv()[:2], (JOB_STATUS, job))
                self.assertEqual(w.take_job()[0], other)
                w.finish(other)
                self.assertEqual(c.recv()[:2], (JOB_STATUS, other))
                self.assertTrue(c.quiet())  # one final status each
                w.close()

    def test_lost_job_moves_to_idle_worker(self):
        w1, w2 = self.peer(WORKER), self.peer(WORKER)
        job = self.peer(CLIENT).submit(b"CMD=x\n", [(b"f", b"data")])
        w1.take_job()
        w1.close()
        self.assertEqual(w2.take_job(), (job, b"CMD=x\n", {b"f": b"data"}))

    def test_misbehaving_worker(self):
        c = self.peer(CLIENT)
        job = c.submit()
        w = self.peer(WORKER)
        w.take_job()
        w.send(JOB_RESULT, job + 1, result())  # not its job
        self.assertEqual(w.error(), (JOB_RESULT, NO_SUCH_JOB))
        w.send(JOB_RESULT, job, result()[:-1])  # malformed
        self.assertEqual(w.error(), (JOB_RESULT, BAD_PAYLOAD))
        self.assertTrue(w.closed())
        w = self.peer(WORKER)
        w.take_job()
        w.send(ERROR, job, struct.pack(">BH", JOB_ASSIGN, BAD_PAYLOAD) +
               wire_str(b"cannot"))
        self.assertTrue(w.closed())
        w = self.peer(WORKER)
        self.assertEqual(w.take_job()[0], job)
        w.finish(job)
        self.assertEqual(c.recv()[:2], (JOB_STATUS, job))
        w.send(JOB_RESULT, job, result())  # duplicate result
        self.assertEqual(w.error(), (JOB_RESULT, NO_SUCH_JOB))

    def test_unreadable_staging_fails_job(self):
        """It must not block the queue head, and the next job must run."""
        c = self.peer(CLIENT)
        bad = c.submit(b"CMD=x\n", [(b"f", b"data")])
        good = c.submit()
        os.unlink(os.path.join(self.tmp.name, "staging", str(bad), "f"))
        w1 = self.peer(WORKER)
        mtype, job, p = c.recv()
        self.assertEqual((mtype, job, p[0]), (JOB_STATUS, bad, FAILED))
        w1.close()
        self.assertEqual(self.peer(WORKER).take_job()[0], good)

    # ---- phase 6 ---------------------------------------------------------

    def test_cancel_status_list(self):
        sub, other = self.peer(CLIENT), self.peer(CLIENT)
        job = sub.submit(b"CMD=" + b"x" * 100 + b"\n", [(b"f", b"data")])
        self.assertEqual(other.list(), [(job, QUEUED, 0, b"x" * 64)])
        other.send(CANCEL_REQ, job)
        self.assertEqual(other.recv(),
                         (ACK, job, struct.pack(">BI", CANCEL_REQ, job)))
        zeros = bytes([CANCELLED]) + bytes(13)
        self.assertEqual(sub.recv(), (JOB_STATUS, job, zeros))
        self.assertEqual(other.status(job), zeros)
        self.assertEqual(self.staged(), [])

        w = self.peer(WORKER)
        self.assertTrue(w.quiet())  # the cancelled job isn't dispatched
        job2 = sub.submit()
        w.take_job()
        for j, code in ((job2, NOT_CANCELLABLE), (job, NOT_CANCELLABLE),
                        (999, NO_SUCH_JOB), (0, NO_SUCH_JOB)):
            other.send(CANCEL_REQ, j)
            self.assertEqual(other.error(), (CANCEL_REQ, code))
        other.send(STATUS_REQ, 999)
        self.assertEqual(other.error(), (STATUS_REQ, NO_SUCH_JOB))

    def test_submitter_leaves(self):
        w, c = self.peer(WORKER), self.peer(CLIENT)
        job = c.submit()
        w.take_job()
        c.close()
        c2 = self.peer(CLIENT)  # likely reuses the fd; must not get the result
        w.finish(job, out=b"hi")
        self.eventually(lambda: c2.status(job) ==
                        bytes([COMPLETED]) + result(out=b"hi"))
        self.assertTrue(c2.quiet())

    def test_job_table_full(self):
        c, w = self.peer(CLIENT), None
        jobs = [c.submit() for _ in range(MAX_JOBS)]
        self.assertEqual([j[0] for j in c.list()], jobs)
        p = self.peer(CLIENT)
        p.submit_raw(0, b"CMD=x\n")
        self.assertEqual(p.error(), (JOB_SUBMIT, SERVER_FULL))
        self.assertTrue(p.closed())

        w = self.peer(WORKER)
        for job in jobs[:2]:
            self.assertEqual(w.take_job()[0], job)
            w.finish(job)
            self.assertEqual(c.recv()[:2], (JOB_STATUS, job))
        new = c.submit()  # replaces the job that finished first
        self.assertNotIn(new, jobs)
        c.send(STATUS_REQ, jobs[0])
        self.assertEqual(c.error(), (STATUS_REQ, NO_SUCH_JOB))
        self.assertEqual(c.status(jobs[1])[0], COMPLETED)
        self.assertEqual([j[0] for j in c.list()], jobs[1:] + [new])

    def test_restart_clears_staging(self):
        self.peer(CLIENT).submit(b"CMD=x\n", [(b"f", b"data")])
        self.proc.kill()  # no chance to clean up
        self.proc.wait()
        self.assertEqual(self.staged(), ["1"])
        self.log.seek(0)
        self.log.truncate()
        self.start()
        self.assertEqual(self.staged(), [])
        self.assertEqual(self.peer(CLIENT).submit(), 1)

    def test_second_server_leaves_staging_alone(self):
        self.peer(CLIENT).submit()
        rc = subprocess.run([SERVER], cwd=self.tmp.name,
                            stderr=subprocess.DEVNULL, timeout=5).returncode
        self.assertEqual(rc, 1)  # port in use
        self.assertEqual(self.staged(), ["1"])


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("usage: test_server.py path/to/server [unittest args]")
    SERVER = os.path.abspath(sys.argv.pop(1))
    unittest.main()
