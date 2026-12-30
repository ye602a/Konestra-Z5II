# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""Exercise HEAD, real pipe cancellation, SCM_RIGHTS replay and delivery."""
import array
import concurrent.futures
import hashlib
import http.client
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import unittest


class StreamingTest(unittest.TestCase):
    def test_peer(self):
        root=Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmp:
            peer=Path(tmp)/"kpeer"
            subprocess.run(["gcc-13","-std=c11","-Wall","-Wextra","-Werror","-O1",
                            "-fsanitize=address,undefined","-no-pie","-fno-omit-frame-pointer",
                            str(root/"wireless/kpeer_phase1.c"),"-o",peer],check=True)
            self.replay(peer)

    def test_disconnected_client(self):
        self.replay(None)

    def replay(self,peer):
        data = bytes(range(256))*32768
        with socket.socket() as probe:
            probe.bind(("127.0.0.1", 0))
            port = probe.getsockname()[1]
        control, child = socket.socketpair()
        control.settimeout(8)
        program = Path(__file__).resolve().parents[1]/"build/wireless/konestra-sendd-san"
        args = [program, "web", "--bind", "127.0.0.1", "--port", str(port), "--http-lan",
                "--token", "abcdef21", "--pipe", "DSC_4026.JPG", "--size", str(len(data)),
                "--ttl", "20", "--replay-sock", str(child.fileno())]
        with control, child, subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                             pass_fds=(child.fileno(),)) as p:
            child.close()
            try:
                for _ in range(5):
                    if p.stdout.readline().startswith(b"URL "):
                        break
                else:
                    self.fail("sendd failed to reach ready state")
                def request(method, path):
                    c = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
                    try:
                        c.request(method, path+"?t=abcdef21")
                        reply = c.getresponse()
                        self.assertEqual(reply.status, 200)
                        if method=="HEAD":
                            self.assertEqual(int(reply.getheader("Content-Length")), len(data))
                        return reply.read()
                    finally:
                        c.close()
                self.assertNotIn(b"<img", request("GET", "/"))
                for path in ("/photo/full", "/photo/download"):
                    self.assertEqual(request("HEAD", path), b"")
                with concurrent.futures.ThreadPoolExecutor(2) as workers:
                    def feed(f):
                        with f:
                            f.write(data)
                    first=workers.submit(feed, p.stdin)
                    with socket.create_connection(("127.0.0.1",port),timeout=5) as client:
                        client.sendall(b"GET /photo/download?t=abcdef21 HTTP/1.1\r\nHost: localhost\r\n\r\n")
                        self.assertIn(b"200 OK",client.recv(1024))
                        client.setsockopt(socket.SOL_SOCKET,socket.SO_LINGER,struct.pack("ii",1,0))
                    first.result(8)
                    self.assertIsNone(p.poll())
                    self.assertEqual(request("HEAD","/photo/download"),b"")
                    if peer:
                        retry=workers.submit(subprocess.check_output,[peer,"web-token",str(port),
                                             "abcdef21",str(len(data)),"rc2"],timeout=12)
                    else:
                        retry=workers.submit(request,"GET","/photo/download")
                    self.assertEqual(control.recv(1),b"R")
                    rd,wr=os.pipe()
                    with os.fdopen(rd,"rb"):
                        control.sendmsg([b"K"],[(socket.SOL_SOCKET,socket.SCM_RIGHTS,array.array("i",[rd]))])
                    feed(os.fdopen(wr,"wb"))
                    if peer:
                        self.assertIn(hashlib.sha256(data).hexdigest().encode(),retry.result(14))
                    else:
                        self.assertEqual(retry.result(8),data)
                    self.assertEqual(control.recv(1),b"D")
                self.assertEqual(p.wait(4),0)
            finally:
                if p.poll() is None:
                    p.terminate()


if __name__ == "__main__":
    unittest.main()
